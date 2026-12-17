#pragma once

#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <deque>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

class DmaBuffer;

// A picture ready to upload: premultiplied RGBA. Square unless `height` is set. A window picture
// can instead live in a GPU buffer (`dma`), with no pixels here.
struct Image {
    std::uint64_t id = 0;  // unique, for caching
    // The same id with a newer version is the same picture changed (a live window): the
    // renderer replaces what it holds instead of making a new texture.
    std::uint64_t version = 0;
    int size = 0;          // width in pixels, and the height of a square one
    int height = 0;        // 0 for a square picture
    std::vector<unsigned char> pixels;
    std::shared_ptr<const DmaBuffer> dma;  // the picture is this buffer, not `pixels`
    bool flipped = false;                  // rows run bottom to top (only for `dma`)
};

// A number no other picture has.
std::uint64_t newImageId();

// Fetches and decodes cover art on a worker thread, so a slow server never
// stalls the shell. Accepts file, http, https and data URLs.
class ArtLoader {
public:
    ArtLoader();
    ~ArtLoader();
    ArtLoader(const ArtLoader&) = delete;
    ArtLoader& operator=(const ArtLoader&) = delete;

    // Becomes readable when something has finished loading.
    int fd() const { return event_; }
    // Call when fd() is readable. True if a new picture is available.
    bool collect();

    // The picture, or nullptr while it loads or if it cannot be loaded. The
    // first call for a URL starts loading it.
    std::shared_ptr<const Image> get(const std::string& url);
    // True while the answer for a URL is still on its way.
    bool loading(const std::string& url) const;
    // Lets a URL that failed be tried again.
    void retry(const std::string& url);

private:
    struct Entry {
        bool done = false;
        std::shared_ptr<const Image> image;
        std::uint64_t lastUse = 0;
    };

    void work();
    std::shared_ptr<const Image> load(const std::string& url);

    int event_ = -1;
    std::map<std::string, Entry> cache_;  // main thread only
    std::uint64_t useCounter_ = 0;

    std::mutex mutex_;  // guards the queues and stopping_
    std::condition_variable wake_;
    std::deque<std::string> wanted_;
    std::deque<std::pair<std::string, std::shared_ptr<const Image>>> finished_;
    bool stopping_ = false;
    std::atomic<bool> abort_ = false;  // cuts a download short on shutdown
    std::thread thread_;
};
