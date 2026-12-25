#include "art.hpp"

#include <curl/curl.h>
#include <gdk-pixbuf/gdk-pixbuf.h>
#include <sys/eventfd.h>
#include <sys/stat.h>
#include <unistd.h>

#include <algorithm>
#include <cerrno>
#include <cstdio>
#include <filesystem>
#include <stdexcept>
#include <system_error>

#include "steamicons.hpp"

namespace {

// Art URLs can come from any program or website, so everything is bounded.
constexpr std::size_t maxBytes = 12 * 1024 * 1024;
constexpr int targetSize = 768;  // the large cover is 232 px: sharp up to a 3x screen
constexpr std::size_t cacheLimit = 64;
constexpr std::size_t queueLimit = 24;

using Bytes = std::vector<unsigned char>;

struct Download {
    Bytes bytes;
    const std::atomic<bool>* abort;
};

std::size_t onData(char* data, std::size_t size, std::size_t count, void* user) {
    auto& download = *static_cast<Download*>(user);
    const std::size_t length = size * count;
    if (download.bytes.size() + length > maxBytes) return 0;  // stops the transfer
    download.bytes.insert(download.bytes.end(), data, data + length);
    return length;
}

int onProgress(void* user, curl_off_t, curl_off_t, curl_off_t, curl_off_t) {
    return static_cast<Download*>(user)->abort->load() ? 1 : 0;
}

Bytes download(const std::string& url, const std::atomic<bool>& abort, std::string* problem = nullptr) {
    CURL* curl = curl_easy_init();
    if (!curl) return {};
    Download result{{}, &abort};
    curl_easy_setopt(curl, CURLOPT_URL, url.c_str());
    curl_easy_setopt(curl, CURLOPT_PROTOCOLS_STR, "http,https");
    curl_easy_setopt(curl, CURLOPT_REDIR_PROTOCOLS_STR, "http,https");
    curl_easy_setopt(curl, CURLOPT_FOLLOWLOCATION, 1L);
    curl_easy_setopt(curl, CURLOPT_MAXREDIRS, 5L);
    curl_easy_setopt(curl, CURLOPT_FAILONERROR, 1L);
    curl_easy_setopt(curl, CURLOPT_CONNECTTIMEOUT, 5L);
    curl_easy_setopt(curl, CURLOPT_TIMEOUT, 15L);
    curl_easy_setopt(curl, CURLOPT_NOSIGNAL, 1L);
    curl_easy_setopt(curl, CURLOPT_USERAGENT, "NewShell/" NEWSHELL_VERSION);
    curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, onData);
    curl_easy_setopt(curl, CURLOPT_WRITEDATA, &result);
    curl_easy_setopt(curl, CURLOPT_NOPROGRESS, 0L);
    curl_easy_setopt(curl, CURLOPT_XFERINFOFUNCTION, onProgress);
    curl_easy_setopt(curl, CURLOPT_XFERINFODATA, &result);
    const CURLcode code = curl_easy_perform(curl);
    if (problem && code != CURLE_OK) {
        long status = 0;
        curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &status);
        *problem = code == CURLE_HTTP_RETURNED_ERROR ? "the server answered " + std::to_string(status) : curl_easy_strerror(code);
    }
    curl_easy_cleanup(curl);
    return code == CURLE_OK ? std::move(result.bytes) : Bytes{};
}

Bytes readPath(const std::string& path) {
    Bytes bytes;
    // Only ordinary files: never a pipe or device that could block or never end.
    struct stat info{};
    if (stat(path.c_str(), &info) == 0 && S_ISREG(info.st_mode) &&
        static_cast<std::size_t>(info.st_size) <= maxBytes) {
        if (std::FILE* file = std::fopen(path.c_str(), "rb")) {
            bytes.resize(static_cast<std::size_t>(info.st_size));
            bytes.resize(std::fread(bytes.data(), 1, bytes.size(), file));
            std::fclose(file);
        }
    }
    return bytes;
}

Bytes readFile(const std::string& url) {
    gchar* path = g_filename_from_uri(url.c_str(), nullptr, nullptr);
    if (!path) return {};
    Bytes bytes = readPath(path);
    g_free(path);
    return bytes;
}

// Written beside and moved into place, so that half a file is never read.
void keepFile(const std::string& path, const Bytes& bytes) {
    std::error_code error;
    std::filesystem::create_directories(std::filesystem::path(path).parent_path(), error);
    const std::string temporary = path + ".tmp";
    std::FILE* file = std::fopen(temporary.c_str(), "wb");
    if (!file) return;
    const bool written = std::fwrite(bytes.data(), 1, bytes.size(), file) == bytes.size();
    if (std::fclose(file) == 0 && written) std::filesystem::rename(temporary, path, error);
    else std::filesystem::remove(temporary, error);
}

Bytes readDataUrl(const std::string& url) {
    const std::size_t comma = url.find(',');
    if (comma == std::string::npos || url.size() > maxBytes ||
        url.substr(0, comma).find(";base64") == std::string::npos)
        return {};
    gsize length = 0;
    guchar* decoded = g_base64_decode(url.c_str() + comma + 1, &length);
    Bytes bytes(decoded, decoded + length);
    g_free(decoded);
    return bytes;
}

// Scales while decoding, so a huge picture does not need huge memory.
void onSizeKnown(GdkPixbufLoader* loader, int width, int height, gpointer data) {
    const int shorter = std::min(width, height);
    const int longer = std::max(width, height);
    if (shorter <= 0 || static_cast<long long>(width) * height > 60'000'000) {
        gdk_pixbuf_loader_set_size(loader, 0, 0);  // refuse
        return;
    }
    // The whole picture, its longer side at most this: no cropping later.
    if (const int whole = *static_cast<const int*>(data); whole > 0) {
        const double fit = std::min(1.0, static_cast<double>(whole) / longer);
        gdk_pixbuf_loader_set_size(loader, std::max(1, static_cast<int>(width * fit + 0.5)),
                                   std::max(1, static_cast<int>(height * fit + 0.5)));
        return;
    }
    double scale = std::min(1.0, static_cast<double>(targetSize) / shorter);
    scale = std::min(scale, 4.0 * targetSize / longer);  // very wide pictures
    gdk_pixbuf_loader_set_size(loader, std::max(1, static_cast<int>(width * scale + 0.5)),
                               std::max(1, static_cast<int>(height * scale + 0.5)));
}

// Decodes, crops to the central square (unless `whole` asks for the whole picture, scaled down to
// that many pixels on its longer side) and premultiplies.
std::shared_ptr<Image> decode(const Bytes& bytes, int whole = 0) {
    if (bytes.empty()) return nullptr;
    GdkPixbufLoader* loader = gdk_pixbuf_loader_new();
    g_signal_connect(loader, "size-prepared", G_CALLBACK(onSizeKnown), &whole);
    const bool written = gdk_pixbuf_loader_write(loader, bytes.data(), bytes.size(), nullptr);
    // The loader must be closed even after a failed write.
    const bool closed = gdk_pixbuf_loader_close(loader, nullptr);
    GdkPixbuf* pixbuf = written && closed ? gdk_pixbuf_loader_get_pixbuf(loader) : nullptr;

    std::shared_ptr<Image> image;
    if (pixbuf && gdk_pixbuf_get_bits_per_sample(pixbuf) == 8) {
        const int width = gdk_pixbuf_get_width(pixbuf);
        const int height = gdk_pixbuf_get_height(pixbuf);
        const int channels = gdk_pixbuf_get_n_channels(pixbuf);
        const int stride = gdk_pixbuf_get_rowstride(pixbuf);
        const guchar* source = gdk_pixbuf_read_pixels(pixbuf);
        const int size = whole > 0 ? width : std::min(width, height);
        const int rows = whole > 0 ? height : size;
        if (size > 0 && rows > 0 && (channels == 3 || channels == 4)) {
            image = std::make_shared<Image>();
            image->size = size;
            if (rows != size) image->height = rows;
            image->pixels.resize(static_cast<std::size_t>(size) * rows * 4);
            unsigned char* out = image->pixels.data();
            for (int y = 0; y < rows; ++y) {
                const guchar* in = source + static_cast<std::size_t>((height - rows) / 2 + y) * stride +
                                   static_cast<std::size_t>((width - size) / 2) * channels;
                for (int x = 0; x < size; ++x, in += channels, out += 4) {
                    const int alpha = channels == 4 ? in[3] : 255;
                    for (int c = 0; c < 3; ++c)
                        out[c] = static_cast<unsigned char>((in[c] * alpha + 127) / 255);
                    out[3] = static_cast<unsigned char>(alpha);
                }
            }
        }
    }
    g_object_unref(loader);  // owns the pixbuf
    return image;
}

}  // namespace

std::shared_ptr<Image> pictureOfIco(const std::vector<unsigned char>& bytes) {
    // One that cannot be read leaves the next smaller one.
    for (const std::vector<unsigned char>& one : picturesOfIco(bytes)) {
        if (auto image = imageOfIco(one)) return image;
        if (auto image = decode(one, 256)) return image;
    }
    return nullptr;
}

std::vector<unsigned char> fetchPicture(const std::string& url, std::string& problem) {
    const std::atomic<bool> never = false;
    return download(url, never, &problem);
}

std::uint64_t newImageId() {
    static std::atomic<std::uint64_t> next = 1;
    return next++;
}

ArtLoader::ArtLoader() {
    // Must happen before any thread uses curl.
    if (curl_global_init(CURL_GLOBAL_DEFAULT) != CURLE_OK)
        throw std::runtime_error("curl_global_init failed");
    event_ = eventfd(0, EFD_CLOEXEC | EFD_NONBLOCK);
    if (event_ < 0) throw std::system_error(errno, std::generic_category(), "eventfd");
    thread_ = std::thread([this] { work(); });
}

ArtLoader::~ArtLoader() {
    {
        const std::lock_guard lock(mutex_);
        stopping_ = true;
    }
    abort_ = true;
    wake_.notify_all();
    thread_.join();
    close(event_);
    curl_global_cleanup();
}

std::shared_ptr<const Image> ArtLoader::get(const std::string& url) {
    if (url.empty()) return nullptr;
    if (const auto found = cache_.find(url); found != cache_.end()) {
        found->second.lastUse = ++useCounter_;
        return found->second.image;
    }

    if (cache_.size() >= cacheLimit) {
        auto oldest = cache_.end();
        for (auto it = cache_.begin(); it != cache_.end(); ++it) {
            if (it->second.done &&
                (oldest == cache_.end() || it->second.lastUse < oldest->second.lastUse))
                oldest = it;
        }
        if (oldest != cache_.end()) cache_.erase(oldest);
    }

    cache_[url] = {.done = false, .image = nullptr, .lastUse = ++useCounter_};
    {
        const std::lock_guard lock(mutex_);
        wanted_.push_back(url);
        // Far behind (tracks skipped quickly): give up on the oldest.
        if (wanted_.size() > queueLimit) {
            cache_.erase(wanted_.front());
            wanted_.pop_front();
        }
    }
    wake_.notify_one();
    return nullptr;
}

bool ArtLoader::loading(const std::string& url) const {
    const auto found = cache_.find(url);
    return found != cache_.end() && !found->second.done;
}

void ArtLoader::retry(const std::string& url) {
    const auto found = cache_.find(url);
    if (found != cache_.end() && found->second.done && !found->second.image) cache_.erase(found);
}

bool ArtLoader::collect() {
    std::uint64_t count = 0;
    if (read(event_, &count, sizeof count) < 0) return false;

    bool arrived = false;
    const std::lock_guard lock(mutex_);
    for (auto& [url, image] : finished_) {
        const auto found = cache_.find(url);
        if (found == cache_.end()) continue;
        found->second.done = true;
        found->second.image = std::move(image);
        arrived |= found->second.image != nullptr;
    }
    finished_.clear();
    return arrived;
}

void ArtLoader::work() {
    while (true) {
        std::string url;
        {
            std::unique_lock lock(mutex_);
            wake_.wait(lock, [this] { return stopping_ || !wanted_.empty(); });
            if (stopping_) return;
            // Newest first: it is the one on screen.
            url = std::move(wanted_.back());
            wanted_.pop_back();
        }
        std::shared_ptr<const Image> image;
        try {
            image = load(url);
        } catch (const std::exception&) {  // e.g. out of memory
        }
        if (!image) std::fprintf(stderr, "could not load cover art: %.100s\n", url.c_str());
        {
            const std::lock_guard lock(mutex_);
            finished_.emplace_back(std::move(url), std::move(image));
        }
        const std::uint64_t one = 1;
        if (write(event_, &one, sizeof one) < 0) std::perror("eventfd");
    }
}

std::shared_ptr<const Image> ArtLoader::load(const std::string& requested) {
    // "whole:" and "thumb:" in front of a file URL: the picture uncropped, at most 640 or 96 pixels.
    std::string url = requested;
    int whole = 0;
    if (url.starts_with("whole:")) {
        whole = 640;
        url.erase(0, 6);
    } else if (url.starts_with("bigicon:")) {  // the same, larger
        whole = 320;
        url.erase(0, 8);
        if (const std::size_t mark = url.find('#'); mark != std::string::npos) url.resize(mark);
    } else if (url.starts_with("icon:")) {  // a file on the desktop
        whole = 160;
        url.erase(0, 5);
        if (const std::size_t mark = url.find('#'); mark != std::string::npos) url.resize(mark);  // "#" and what tells versions apart
    } else if (url.starts_with("thumb:")) {
        whole = 96;
        url.erase(0, 6);
    }
    Bytes bytes;
    if (url.starts_with("steamicon:")) {
        whole = 256;
        const SteamIconPlaces places = steamIconPlaces(url);
        // The largest there is, and only what can be shown: a server's page about an error is not an icon.
        std::shared_ptr<Image> icon;
        const auto consider = [&](const Bytes& found) {
            auto image = pictureOfIco(found);
            if (!image || (icon && icon->size >= image->size)) return false;
            icon = std::move(image);
            return true;
        };
        for (const std::string& file : places.files) consider(readPath(file));
        for (std::size_t i = 0; i < places.addresses.size() && !icon && !abort_; ++i) {
            const Bytes found = download(places.addresses[i], abort_);
            if (consider(found)) keepFile(places.keep, found);
        }
        if (icon) icon->id = newImageId();
        return icon;
    } else if (url.starts_with("http://") || url.starts_with("https://")) {
        bytes = download(url, abort_);
    } else if (url.starts_with("file://")) {
        bytes = readFile(url);
    } else if (url.starts_with("data:")) {
        bytes = readDataUrl(url);
    }
    auto image = decode(bytes, whole);
    if (image) image->id = newImageId();
    return image;
}
