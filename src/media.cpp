#include "media.hpp"

#include <algorithm>
#include <cctype>
#include <cerrno>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <stdexcept>
#include <string_view>
#include <utility>

#include "config.hpp"
#include "dbus.hpp"

namespace {

using dbus::busName;
using dbus::busPath;
using dbus::clipped;
using dbus::properties;
using dbus::readDictionary;
using dbus::readVariant;
using dbus::Value;

constexpr const char* prefix = "org.mpris.MediaPlayer2.";
constexpr const char* objectPath = "/org/mpris/MediaPlayer2";
constexpr const char* rootInterface = "org.mpris.MediaPlayer2";
constexpr const char* playerInterface = "org.mpris.MediaPlayer2.Player";
constexpr double microseconds = 1e6;

bool wanted(std::string_view name) {
    if (!name.starts_with(prefix)) return false;
    name.remove_prefix(std::strlen(prefix));
    return std::ranges::none_of(config::ignoredPlayers, [&](std::string_view ignored) {
        // "firefox" matches "firefox" and "firefox.instance_1", not "firefoxy".
        return name.starts_with(ignored) &&
               (name.size() == ignored.size() || name[ignored.size()] == '.');
    });
}

// A duration or position from a player, or 0 if it makes no sense. Some report
// the largest possible number for live streams.
double seconds(double value) {
    constexpr double week = 7 * 24 * 3600;
    return std::isfinite(value) && value > 0 && value < week ? value : 0;
}

}  // namespace

struct Media::Player {
    Media* media;
    std::string name;   // well-known bus name
    std::string owner;  // unique name, which signals come from
    std::string identity;

    bool loaded = false;
    std::string status;
    std::string title, artist, album, artUrl, trackId;
    double length = 0;
    double rate = 1;
    double position = 0;  // as of positionTime
    Clock::time_point positionTime{};
    bool canPrevious = false, canNext = false, canPlay = false, canPause = false;
    bool canSeek = false;
    bool shuffle = false;
    std::string loop = "None";  // or "Track" or "Playlist"
    std::uint64_t activity = 0;  // larger = played more recently
    // Stays on screen while the next cover loads.
    std::shared_ptr<const Image> shownArt;

    // Pending requests; releasing a slot cancels its reply.
    sd_bus_slot* ownerCall = nullptr;
    sd_bus_slot* propertiesCall = nullptr;
    sd_bus_slot* identityCall = nullptr;
    sd_bus_slot* positionCall = nullptr;
    bool stale = false;  // changed again while a request was under way

    ~Player() {
        for (sd_bus_slot* slot : {ownerCall, propertiesCall, identityCall, positionCall})
            sd_bus_slot_unref(slot);
    }
};

Media::Media(ArtLoader& art) : art_(art) {}

std::unique_ptr<Media> Media::connect(ArtLoader& art) {
    std::unique_ptr<Media> media(new Media(art));
    try {
        media->setUp();
    } catch (const std::exception& error) {
        std::fprintf(stderr, "media controls unavailable: %s\n", error.what());
        return nullptr;
    }
    return media;
}

void Media::setUp() {
    const auto check = [](int result, const char* what) {
        if (result < 0)
            throw std::runtime_error(std::string(what) + ": " + std::strerror(-result));
    };
    check(sd_bus_open_user(&bus_), "connecting to the session bus");

    // Subscribe before listing, so nothing is missed in between.
    const auto match = [&](const char* rule, sd_bus_message_handler_t handler) {
        sd_bus_slot* slot = nullptr;
        check(sd_bus_add_match(bus_, &slot, rule, handler, this), "subscribing to signals");
        matches_.push_back(slot);
    };
    match("type='signal',sender='org.freedesktop.DBus',interface='org.freedesktop.DBus',"
          "member='NameOwnerChanged',arg0namespace='org.mpris.MediaPlayer2'",
          onNameOwnerChanged);
    match("type='signal',path='/org/mpris/MediaPlayer2',"
          "interface='org.freedesktop.DBus.Properties',member='PropertiesChanged'",
          onPropertiesChanged);
    match("type='signal',path='/org/mpris/MediaPlayer2',"
          "interface='org.mpris.MediaPlayer2.Player',member='Seeked'",
          onSeeked);

    check(sd_bus_call_method_async(bus_, nullptr, busName, busPath, busName, "ListNames",
                                   onNames, this, ""),
          "listing players");
}

Media::~Media() {
    players_.clear();
    for (sd_bus_slot* slot : matches_) sd_bus_slot_unref(slot);
    sd_bus_flush_close_unref(bus_);
}

int Media::fd() const { return bus_ ? sd_bus_get_fd(bus_) : -1; }

short Media::events() const {
    const int events = bus_ ? sd_bus_get_events(bus_) : 0;
    return events > 0 ? static_cast<short>(events) : 0;
}

int Media::timeout() const {
    int wait = dbus::timeout(bus_);
    if (settling_) {
        const auto left = std::chrono::ceil<std::chrono::milliseconds>(settleAt_ - Clock::now());
        const int ms = static_cast<int>(std::max<long long>(0, left.count()));
        wait = wait < 0 ? ms : std::min(wait, ms);
    }
    return wait;
}

bool Media::process() {
    while (bus_) {
        const int result = sd_bus_process(bus_, nullptr);
        if (result == 0) break;
        if (result < 0) {
            std::fprintf(stderr, "lost the session bus: %s\n", std::strerror(-result));
            players_.clear();
            for (sd_bus_slot* slot : matches_) sd_bus_slot_unref(slot);
            matches_.clear();
            bus_ = sd_bus_close_unref(bus_);
            changed_ = true;
        }
    }
    // A change starts the wait for the details to settle; a song is new when the
    // playing player's title or artist differ from the last one announced.
    if (changed_) {
        settling_ = true;
        settleAt_ = Clock::now() + std::chrono::milliseconds(400);
    }
    if (settling_ && Clock::now() >= settleAt_) {
        settling_ = false;
        const Player* current = selected();
        if (current && current->status == "Playing" && !current->title.empty()) {
            const std::string key = current->name + '|' + current->title + '|' + current->artist;
            if (key != lastSong_) {
                lastSong_ = key;
                songChanged_ = true;
                changed_ = true;
            }
        }
    }
    return std::exchange(changed_, false);
}

void Media::addPlayer(const std::string& name, const std::string& owner) {
    if (!wanted(name)) return;
    auto player = std::make_unique<Player>();
    player->media = this;
    player->name = name;
    player->owner = owner;
    Player& added = *(players_[name] = std::move(player));
    if (owner.empty()) {
        fetchOwner(added);
    } else {
        fetchIdentity(added);
        fetch(added);
    }
}

void Media::removePlayer(const std::string& name) {
    if (players_.erase(name) == 0) return;
    changed_ = true;
    chooseSelected();
}

void Media::fetchOwner(Player& player) {
    sd_bus_slot_unref(std::exchange(player.ownerCall, nullptr));
    sd_bus_call_method_async(bus_, &player.ownerCall, busName, busPath, busName, "GetNameOwner",
                             onOwner, &player, "s", player.name.c_str());
}

void Media::fetch(Player& player) {
    if (player.propertiesCall) {
        player.stale = true;  // ask again once this one is answered
        return;
    }
    sd_bus_call_method_async(bus_, &player.propertiesCall, player.name.c_str(), objectPath,
                             properties, "GetAll", onProperties, &player, "s", playerInterface);
}

void Media::fetchIdentity(Player& player) {
    sd_bus_slot_unref(std::exchange(player.identityCall, nullptr));
    sd_bus_call_method_async(bus_, &player.identityCall, player.name.c_str(), objectPath,
                             properties, "Get", onIdentity, &player, "ss", rootInterface,
                             "Identity");
}

void Media::syncPosition() {
    Player* player = selected();
    if (!player) return;
    sd_bus_slot_unref(std::exchange(player->positionCall, nullptr));
    sd_bus_call_method_async(bus_, &player->positionCall, player->name.c_str(), objectPath,
                             properties, "Get", onPosition, player, "ss", playerInterface,
                             "Position");
}

int Media::onNames(sd_bus_message* reply, void* data, sd_bus_error*) {
    auto& media = *static_cast<Media*>(data);
    if (sd_bus_message_is_method_error(reply, nullptr)) return 0;
    if (sd_bus_message_enter_container(reply, 'a', "s") < 0) return 0;
    const char* name = nullptr;
    while (sd_bus_message_read_basic(reply, 's', &name) > 0) {
        if (!media.players_.contains(name)) media.addPlayer(name, "");
    }
    return 0;
}

int Media::onNameOwnerChanged(sd_bus_message* signal, void* data, sd_bus_error*) {
    auto& media = *static_cast<Media*>(data);
    const char *name = nullptr, *before = nullptr, *after = nullptr;
    if (sd_bus_message_read(signal, "sss", &name, &before, &after) < 0) return 0;
    media.removePlayer(name);
    if (*after) media.addPlayer(name, after);
    return 0;
}

Media::Player* Media::playerOwnedBy(const char* sender) const {
    if (!sender) return nullptr;
    for (const auto& [name, player] : players_) {
        if (player->owner == sender) return player.get();
    }
    return nullptr;
}

int Media::onPropertiesChanged(sd_bus_message* signal, void* data, sd_bus_error*) {
    auto& media = *static_cast<Media*>(data);
    // One program can own several names, so refresh every match.
    const char* sender = sd_bus_message_get_sender(signal);
    for (const auto& [name, player] : media.players_) {
        if (sender && player->owner == sender) media.fetch(*player);
    }
    return 0;
}

int Media::onSeeked(sd_bus_message* signal, void* data, sd_bus_error*) {
    auto& media = *static_cast<Media*>(data);
    std::int64_t position = 0;
    if (sd_bus_message_read(signal, "x", &position) < 0) return 0;
    if (Player* player = media.playerOwnedBy(sd_bus_message_get_sender(signal))) {
        player->position = seconds(position / microseconds);
        player->positionTime = Clock::now();
        media.changed_ = true;
    }
    return 0;
}

int Media::onOwner(sd_bus_message* reply, void* data, sd_bus_error*) {
    auto& player = *static_cast<Player*>(data);
    Media& media = *player.media;
    player.ownerCall = sd_bus_slot_unref(player.ownerCall);
    const char* owner = nullptr;
    if (sd_bus_message_is_method_error(reply, nullptr) ||
        sd_bus_message_read(reply, "s", &owner) < 0)
        return 0;
    player.owner = owner;
    media.fetchIdentity(player);
    media.fetch(player);
    return 0;
}

int Media::onIdentity(sd_bus_message* reply, void* data, sd_bus_error*) {
    auto& player = *static_cast<Player*>(data);
    player.identityCall = sd_bus_slot_unref(player.identityCall);
    if (sd_bus_message_is_method_error(reply, nullptr)) return 0;
    player.identity = clipped(readVariant(reply).text);
    player.media->changed_ = true;
    return 0;
}

int Media::onProperties(sd_bus_message* reply, void* data, sd_bus_error*) {
    auto& player = *static_cast<Player*>(data);
    Media& media = *player.media;
    player.propertiesCall = sd_bus_slot_unref(player.propertiesCall);

    if (!sd_bus_message_is_method_error(reply, nullptr)) {
        const bool wasPlaying = player.status == "Playing";
        const std::string previousTrack = player.title + '\n' + player.artUrl;
        // Anything missing from the reply goes back to its default.
        std::string status, title, artist, album, artUrl, trackId;
        double length = 0, rate = 1, position = 0;
        bool canPrevious = false, canNext = false, canPlay = false, canPause = false;
        bool canSeek = false, shuffle = false;
        std::string loop = "None";

        const bool ok = readDictionary(reply, [&](std::string_view key) {
            if (key == "Metadata") {
                if (sd_bus_message_enter_container(reply, 'v', "a{sv}") < 0) {
                    sd_bus_message_skip(reply, "v");
                    return;
                }
                readDictionary(reply, [&](std::string_view field) {
                    const Value value = readVariant(reply);
                    if (field == "xesam:title") title = clipped(value.text);
                    if (field == "xesam:artist") artist = clipped(value.text);
                    if (field == "xesam:album") album = clipped(value.text);
                    if (field == "mpris:artUrl") artUrl = value.text;
                    if (field == "mpris:trackid") trackId = value.text;
                    if (field == "mpris:length") length = value.number / microseconds;
                });
                sd_bus_message_exit_container(reply);
                return;
            }
            const Value value = readVariant(reply);
            if (key == "PlaybackStatus") status = value.text;
            if (key == "Rate" && value.isNumber) rate = value.number;
            if (key == "Position") position = value.number / microseconds;
            if (key == "CanGoPrevious") canPrevious = value.number != 0;
            if (key == "CanGoNext") canNext = value.number != 0;
            if (key == "CanPlay") canPlay = value.number != 0;
            if (key == "CanPause") canPause = value.number != 0;
            if (key == "CanSeek") canSeek = value.number != 0;
            if (key == "Shuffle") shuffle = value.number != 0;
            if (key == "LoopStatus") loop = value.text;
        });

        if (ok) {
            player.loaded = true;
            player.status = status;
            player.title = title;
            player.artist = artist;
            player.album = album;
            player.artUrl = artUrl;
            player.trackId = trackId;
            // Nonsense values (negative, endless, not a number) count as unknown.
            player.length = seconds(length);
            player.rate = std::isfinite(rate) ? std::clamp(rate, 0.0, 16.0) : 1.0;
            player.position = seconds(position);
            player.positionTime = Clock::now();
            player.canPrevious = canPrevious;
            player.canNext = canNext;
            player.canPlay = canPlay;
            player.canPause = canPause;
            player.canSeek = canSeek;
            player.shuffle = shuffle;
            player.loop = loop;
            // A cover file may not have existed the first time.
            if (previousTrack != title + '\n' + artUrl) media.art_.retry(artUrl);
            if (status == "Playing" && !wasPlaying) media.startedPlaying(player.name);
            media.chooseSelected();
            media.changed_ = true;
        }
    }

    if (std::exchange(player.stale, false)) media.fetch(player);
    return 0;
}

int Media::onPosition(sd_bus_message* reply, void* data, sd_bus_error*) {
    auto& player = *static_cast<Player*>(data);
    player.positionCall = sd_bus_slot_unref(player.positionCall);
    if (sd_bus_message_is_method_error(reply, nullptr)) return 0;
    const Value value = readVariant(reply);
    if (!value.isNumber) return 0;
    player.position = seconds(value.number / microseconds);
    player.positionTime = Clock::now();
    player.media->changed_ = true;
    return 0;
}

// A player that starts playing takes over, unless the current one is playing.
void Media::startedPlaying(const std::string& id) {
    static std::uint64_t counter = 0;
    players_.at(id)->activity = ++counter;
    const Player* current = selected();
    if (!current || current->status != "Playing") selected_ = id;
}

// Keeps the selection while that player is useful, else picks the best one.
void Media::chooseSelected() {
    const auto usable = [](const Player& p) {
        return p.loaded && (!p.title.empty() || p.status == "Playing");
    };
    if (const Player* current = selected(); current && usable(*current)) return;

    const Player* best = nullptr;
    const auto rank = [](const Player& p) {
        return std::pair(p.status == "Playing", p.activity);
    };
    for (const auto& [name, player] : players_) {
        if (usable(*player) && (!best || rank(*player) > rank(*best))) best = player.get();
    }
    selected_ = best ? best->name : "";
}

Media::Player* Media::selected() const {
    const auto found = players_.find(selected_);
    return found == players_.end() ? nullptr : found->second.get();
}

void Media::select(const std::string& id) {
    if (!players_.contains(id)) return;
    selected_ = id;
    changed_ = true;
    syncPosition();
}

double Media::positionOf(const Player& player) {
    double position = player.position;
    if (player.status == "Playing") {
        position += std::chrono::duration<double>(Clock::now() - player.positionTime).count() *
                    player.rate;
    }
    if (player.length > 0) position = std::min(position, player.length);
    return std::max(0.0, position);
}

namespace {
bool isKaiku(const std::string& name, const std::string& identity) {
    std::string both = identity + " " + name;
    std::ranges::transform(both, both.begin(), [](unsigned char c) { return std::tolower(c); });
    return both.find("kaiku") != std::string::npos;
}
}  // namespace

Media::KaikuPlayers Media::kaiku() const {
    KaikuPlayers found;
    const Player* current = selected();
    for (const auto& [name, player] : players_) {
        if (!isKaiku(name, player->identity)) continue;
        found.running = true;
        if (player.get() == current) found.shown = true;
    }
    return found;
}

MediaState Media::state() const {
    MediaState state;
    const Player* current = selected();
    for (const auto& [name, player] : players_) {
        if (!player->loaded || (player->title.empty() && player->status != "Playing")) continue;
        const std::string fallback = name.substr(std::strlen(prefix));
        state.players.push_back({name, player->identity.empty() ? fallback : player->identity,
                                 player.get() == current});
    }
    if (!current) return state;

    state.available = true;
    state.kaiku = isKaiku(current->name, current->identity);
    state.title = current->title.empty() ? "Unknown title" : current->title;
    state.artist = current->artist;
    state.album = current->album;
    state.playing = current->status == "Playing";
    state.canPrevious = current->canPrevious;
    state.canNext = current->canNext;
    state.canToggle = state.playing ? current->canPause : current->canPlay;
    state.canSeek = current->canSeek && current->length > 0;
    state.shuffle = current->shuffle;
    state.repeat = current->loop == "Track" ? 2 : current->loop == "Playlist" ? 1 : 0;
    state.length = current->length;
    state.position = positionOf(*current);
    state.art = art_.get(current->artUrl);
    if (state.art || !art_.loading(current->artUrl)) {
        selected()->shownArt = state.art;
    } else {
        state.art = current->shownArt;
    }
    return state;
}

bool Media::playing() const {
    const Player* current = selected();
    return current && current->status == "Playing";
}

void Media::command(const char* method) {
    const Player* player = selected();
    if (!player) return;
    sd_bus_call_method_async(bus_, nullptr, player->name.c_str(), objectPath, playerInterface,
                             method, onCommandDone, this, "");
}

void Media::toggleShuffle() {
    Player* player = selected();
    if (!player) return;
    player->shuffle = !player->shuffle;
    sd_bus_call_method_async(bus_, nullptr, player->name.c_str(), objectPath, properties, "Set",
                             onCommandDone, this, "ssv", playerInterface, "Shuffle", "b",
                             player->shuffle ? 1 : 0);
    changed_ = true;
}

// Off, then the playlist, then this track.
void Media::cycleRepeat() {
    Player* player = selected();
    if (!player) return;
    player->loop = player->loop == "None" ? "Playlist" : player->loop == "Playlist" ? "Track" : "None";
    sd_bus_call_method_async(bus_, nullptr, player->name.c_str(), objectPath, properties, "Set",
                             onCommandDone, this, "ssv", playerInterface, "LoopStatus", "s",
                             player->loop.c_str());
    changed_ = true;
}

void Media::seek(double fraction) {
    Player* player = selected();
    if (!player || !player->canSeek || player->length <= 0) return;

    const double target = std::clamp(fraction, 0.0, 1.0) * player->length;
    const auto microsecondsOf = [](double seconds) {
        return static_cast<std::int64_t>(std::llround(seconds * microseconds));
    };
    if (sd_bus_object_path_is_valid(player->trackId.c_str())) {
        sd_bus_call_method_async(bus_, nullptr, player->name.c_str(), objectPath,
                                 playerInterface, "SetPosition", onCommandDone, this, "ox",
                                 player->trackId.c_str(), microsecondsOf(target));
    } else {
        // Without a track id only a jump relative to here is possible.
        sd_bus_call_method_async(bus_, nullptr, player->name.c_str(), objectPath,
                                 playerInterface, "Seek", onCommandDone, this, "x",
                                 microsecondsOf(target - positionOf(*player)));
    }
    // Show the new spot right away; the player confirms it shortly.
    player->position = target;
    player->positionTime = Clock::now();
    changed_ = true;
}

int Media::onCommandDone(sd_bus_message* reply, void*, sd_bus_error*) {
    if (const sd_bus_error* error = sd_bus_message_get_error(reply))
        std::fprintf(stderr, "the media player refused: %s\n",
                     error->message ? error->message : error->name);
    return 0;
}
