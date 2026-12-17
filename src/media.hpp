#pragma once

#include <systemd/sd-bus.h>

#include <chrono>
#include <cstdint>
#include <map>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include "art.hpp"

// What the bar shows about media at one moment.
struct MediaState {
    struct Player {
        std::string id;
        std::string name;
        bool selected = false;
    };

    bool available = false;  // there is a player
    std::string title;
    std::string artist;
    std::string album;
    bool playing = false;
    bool canPrevious = false;
    bool canNext = false;
    bool canToggle = false;
    bool canSeek = false;
    bool shuffle = false;
    int repeat = 0;  // 0 off, 1 the playlist, 2 this track
    double length = 0;    // seconds, 0 if unknown
    double position = 0;  // seconds
    std::shared_ptr<const Image> art;
    std::vector<Player> players;
    bool kaiku = false;  // the shown player is Kaiku, which has timed lyrics
};

// Follows MPRIS media players on the session bus. Everything is asynchronous, so
// a player that hangs cannot freeze the bar.
class Media {
public:
    // nullptr when there is no session bus.
    static std::unique_ptr<Media> connect(ArtLoader& art);
    ~Media();
    Media(const Media&) = delete;
    Media& operator=(const Media&) = delete;

    // For the event loop: the socket, the events to wait for and the longest
    // time to sleep in milliseconds (-1 = no limit).
    int fd() const;
    short events() const;
    int timeout() const;
    // Handles whatever has arrived. True if the state changed.
    bool process();

    MediaState state() const;
    // Whether any player is Kaiku, and whether the shown one is.
    struct KaikuPlayers {
        bool running = false;
        bool shown = false;
    };
    KaikuPlayers kaiku() const;
    // True once for each new song that starts playing, after its details have
    // settled (players send title, artist and cover one after another).
    bool songChanged() { return std::exchange(songChanged_, false); }
    // Whether the selected player is playing, so its position is moving.
    bool playing() const;
    void previous() { command("Previous"); }
    void playPause() { command("PlayPause"); }
    void next() { command("Next"); }
    void seek(double fraction);  // 0 to 1 of the track
    void toggleShuffle();
    void cycleRepeat();
    void select(const std::string& id);
    // Asks the selected player where it is; not all announce jumps.
    void syncPosition();

private:
    using Clock = std::chrono::steady_clock;
    struct Player;

    explicit Media(ArtLoader& art);

    void setUp();
    void addPlayer(const std::string& name, const std::string& owner);
    void removePlayer(const std::string& name);
    void fetchOwner(Player& player);
    void fetch(Player& player);
    void fetchIdentity(Player& player);
    void startedPlaying(const std::string& id);
    void chooseSelected();
    Player* selected() const;
    Player* playerOwnedBy(const char* sender) const;
    void command(const char* method);
    static double positionOf(const Player& player);

    static int onNames(sd_bus_message* reply, void* data, sd_bus_error* error);
    static int onNameOwnerChanged(sd_bus_message* signal, void* data, sd_bus_error* error);
    static int onPropertiesChanged(sd_bus_message* signal, void* data, sd_bus_error* error);
    static int onSeeked(sd_bus_message* signal, void* data, sd_bus_error* error);
    static int onOwner(sd_bus_message* reply, void* data, sd_bus_error* error);
    static int onProperties(sd_bus_message* reply, void* data, sd_bus_error* error);
    static int onIdentity(sd_bus_message* reply, void* data, sd_bus_error* error);
    static int onPosition(sd_bus_message* reply, void* data, sd_bus_error* error);
    static int onCommandDone(sd_bus_message* reply, void* data, sd_bus_error* error);

    ArtLoader& art_;
    sd_bus* bus_ = nullptr;
    std::vector<sd_bus_slot*> matches_;
    std::map<std::string, std::unique_ptr<Player>> players_;  // by bus name
    std::string selected_;
    bool changed_ = false;
    bool songChanged_ = false;
    bool settling_ = false;
    Clock::time_point settleAt_{};
    std::string lastSong_;
};
