#pragma once

#include <cmath>
#include <pulse/pulseaudio.h>

#include <chrono>
#include <cstdint>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <vector>

// A microphone or something to play through.
struct AudioDevice {
    std::uint32_t index = 0;
    std::string name;   // the server's id for it
    std::string label;  // what people call it
    float level = 0;    // 1 is 100%
    bool muted = false;

    bool operator==(const AudioDevice&) const = default;
};

// An app that is playing something.
struct AudioStream {
    std::uint32_t index = 0;
    std::string name;
    float level = 0;
    bool muted = false;
    std::string icon, binary;  // what the app calls its icon, and its program, for finding the picture
    int pid = 0;               // its process, which tells a Steam game apart
    std::string application;   // what the app calls itself, without the title of what it plays

    bool operator==(const AudioStream&) const = default;
};

// An app that listens to a microphone.
struct AudioListener {
    std::string application, binary, id;  // what it calls itself, its program, its desktop entry if it says so
    bool muted = false;                   // the microphone is, so it hears nothing

    bool operator==(const AudioListener&) const = default;
};

// What the bar shows about audio at one moment.
struct AudioState {
    bool connected = false;  // to a sound server
    std::vector<AudioDevice> outputs;
    std::vector<AudioDevice> inputs;
    std::string defaultOutput;  // device names
    std::string defaultInput;
    std::vector<AudioStream> apps;
    std::vector<AudioListener> listeners;

    // The default devices, or nullptr.
    const AudioDevice* output() const;
    const AudioDevice* input() const;

    bool operator==(const AudioState&) const = default;
};

// Whose volume: the default output or input, or one app's stream.
struct AudioTarget {
    enum class Kind { Output, Input, App };
    Kind kind = Kind::Output;
    std::uint32_t index = 0;  // the stream, for an app

    bool operator==(const AudioTarget&) const = default;
};

// A level moved by a number of percent, kept between 0 and 100%. A level that
// something else put above 100% can be lowered but is not raised further.
float steppedLevel(float level, int percent);
// A level as the whole percent it is shown as.
inline int percentOf(float level) { return static_cast<int>(std::lround(level * 100)); }

// Volume, mute and default devices through the PulseAudio protocol, which
// PipeWire serves too. libpulse runs on a thread of its own; everything here is
// called from the main thread.
class Audio {
public:
    Audio();
    ~Audio();
    Audio(const Audio&) = delete;
    Audio& operator=(const Audio&) = delete;

    // For the event loop: readable when something changed (-1 without a thread),
    // and the milliseconds until update() has something to do (-1 = nothing).
    int fd() const { return wake_; }
    int timeout() const;
    // Reconnects to the server when it is time to.
    void update();
    // Takes in what has changed. True if the state is different now.
    bool collect();

    const AudioState& state() const { return state_; }

    // Raising a volume also unmutes it.
    void setLevel(const AudioTarget& target, float level);
    void step(const AudioTarget& target, int percent);
    void toggleMute(const AudioTarget& target);
    // Makes the device with this name the default.
    void useOutput(const std::string& name) { useDevice(AudioTarget::Kind::Output, name); }
    void useInput(const std::string& name) { useDevice(AudioTarget::Kind::Input, name); }

private:
    using Clock = std::chrono::steady_clock;

    // A change on its way to the server. While one is, the server's reports are
    // older than what we want, so they are ignored.
    struct Request {
        pa_operation* running = nullptr;
        bool again = false;  // the value changed meanwhile: send it once more
    };

    // A device or stream, as the audio thread knows it.
    struct Node {
        Node() = default;
        Node(const Node&) = delete;
        Node& operator=(const Node&) = delete;
        ~Node();

        Audio* audio = nullptr;
        AudioTarget::Kind kind = AudioTarget::Kind::Output;
        std::uint32_t index = 0;
        std::string name;
        std::string label;
        std::string icon, binary;  // an app's icon name and program
        int pid = 0;
        std::string application, title;
        std::uint32_t client = PA_INVALID_INDEX;  // the client the stream belongs to
        bool clientAsked = false;                // its details were asked for (some servers keep them there)
        pa_cvolume volume{};
        pa_cvolume balance{};  // the last audible volume, to keep the balance
        bool muted = false;
        Request volumeRequest;
        Request muteRequest;
    };
    using Nodes = std::map<std::uint32_t, std::unique_ptr<Node>>;  // by index

    struct DefaultDevice {
        std::string name;
        Request request;
    };

    // Holds libpulse's lock, which its callbacks run under.
    class Lock;

    void connect();
    void disconnect();
    void useDevice(AudioTarget::Kind kind, const std::string& name);
    // The rest runs on the audio thread, or with the lock held.
    Nodes& nodes(AudioTarget::Kind kind);
    Node* find(const AudioTarget& target);
    Node& node(AudioTarget::Kind kind, std::uint32_t index);
    void apply(Node& node, float level);
    void sendVolume(Node& node);
    void sendMute(Node& node);
    void sendDefault(AudioTarget::Kind kind);
    void refresh(const Node& node);
    void notify();
    AudioState snapshot() const;

    static void onContext(pa_context* context, void* data);
    static void onEvent(pa_context* context, pa_subscription_event_type_t event,
                        std::uint32_t index, void* data);
    static void onServer(pa_context* context, const pa_server_info* info, void* data);
    static void onSink(pa_context* context, const pa_sink_info* info, int end, void* data);
    static void onSource(pa_context* context, const pa_source_info* info, int end, void* data);
    static void onStream(pa_context* context, const pa_sink_input_info* info, int end,
                         void* data);
    static void onListener(pa_context* context, const pa_source_output_info* info, int end, void* data);
    static void onClient(pa_context* context, const pa_client_info* info, int end, void* data);
    static void onVolumeSent(pa_context* context, int success, void* data);
    static void onMuteSent(pa_context* context, int success, void* data);
    static void onOutputSent(pa_context* context, int success, void* data);
    static void onInputSent(pa_context* context, int success, void* data);

    int wake_ = -1;  // an eventfd the audio thread writes to
    pa_threaded_mainloop* loop_ = nullptr;
    pa_context* context_ = nullptr;
    bool ready_ = false;  // the context is connected
    bool lost_ = false;   // it failed and needs replacing
    int failures_ = 0;    // in a row
    std::optional<Clock::time_point> retryAt_;

    Nodes outputs_;
    Nodes inputs_;
    Nodes apps_;
    struct Listener {
        AudioListener who;
        std::uint32_t source = PA_INVALID_INDEX;
        bool paused = false;
    };
    std::map<std::uint32_t, Listener> listeners_;  // by index
    DefaultDevice output_;
    DefaultDevice input_;

    AudioState state_;  // the main thread's copy
};
