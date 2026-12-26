#include "audio.hpp"

#include <sys/eventfd.h>
#include <unistd.h>

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <string_view>

namespace {

using namespace std::chrono_literals;

float levelOf(const pa_cvolume& volume) {
    if (volume.channels == 0) return 0;
    return static_cast<float>(pa_cvolume_max(&volume)) / PA_VOLUME_NORM;
}

void forget(pa_operation* operation) {
    if (operation) pa_operation_unref(operation);
}

// Stream titles that say nothing beyond "this is a stream".
bool generic(std::string_view title) {
    for (const std::string_view dull : {"Playback", "playback", "AudioStream", "Audio Stream",
                                        "audio stream", "playStream", "Playback Stream", "playback stream"}) {
        if (title == dull) return true;
    }
    return false;
}

// "Firefox · A video" or just "Spotify".
std::string streamName(std::string_view program, std::string_view title) {
    if (program.empty()) return title.empty() ? "Unknown app" : std::string(title);
    if (title.empty() || title == program || generic(title)) return std::string(program);
    return std::string(program) + " · " + std::string(title);
}

}  // namespace

const AudioDevice* AudioState::output() const {
    const auto found = std::ranges::find(outputs, defaultOutput, &AudioDevice::name);
    return found == outputs.end() ? nullptr : &*found;
}

const AudioDevice* AudioState::input() const {
    const auto found = std::ranges::find(inputs, defaultInput, &AudioDevice::name);
    return found == inputs.end() ? nullptr : &*found;
}

int percentOf(float level) { return static_cast<int>(std::lround(level * 100)); }

float steppedLevel(float level, int percent) {
    const int now = percentOf(level);
    int next = now + percent;
    if (percent > 0) next = std::min(next, std::max(now, 100));
    return static_cast<float>(std::max(next, 0)) / 100;
}

class Audio::Lock {
public:
    explicit Lock(pa_threaded_mainloop* loop) : loop_(loop) { pa_threaded_mainloop_lock(loop_); }
    ~Lock() { pa_threaded_mainloop_unlock(loop_); }
    Lock(const Lock&) = delete;
    Lock& operator=(const Lock&) = delete;

private:
    pa_threaded_mainloop* loop_;
};

// A node that goes away takes its requests along, so their replies never
// arrive.
Audio::Node::~Node() {
    for (Request* request : {&volumeRequest, &muteRequest}) {
        if (!request->running) continue;
        pa_operation_cancel(request->running);
        pa_operation_unref(request->running);
    }
}

Audio::Audio() {
    wake_ = eventfd(0, EFD_CLOEXEC | EFD_NONBLOCK);
    if (wake_ >= 0) loop_ = pa_threaded_mainloop_new();
    if (loop_) {
        pa_threaded_mainloop_set_name(loop_, "shell-audio");
        if (pa_threaded_mainloop_start(loop_) != 0) {
            pa_threaded_mainloop_free(loop_);
            loop_ = nullptr;
        }
    }
    if (!loop_) {
        std::fprintf(stderr, "warning: audio: cannot start; no volume control\n");
        return;
    }
    const Lock lock(loop_);
    connect();
}

Audio::~Audio() {
    if (loop_) {
        {
            const Lock lock(loop_);
            disconnect();
        }
        pa_threaded_mainloop_stop(loop_);
        pa_threaded_mainloop_free(loop_);
    }
    if (wake_ >= 0) close(wake_);
}

void Audio::connect() {
    context_ = pa_context_new(pa_threaded_mainloop_get_api(loop_), "NewShell");
    if (context_) {
        pa_context_set_state_callback(context_, onContext, this);
        // The shell must not start a sound server of its own.
        if (pa_context_connect(context_, nullptr, PA_CONTEXT_NOAUTOSPAWN, nullptr) >= 0) return;
    }
    lost_ = true;
    notify();
}

void Audio::disconnect() {
    if (context_) pa_context_set_state_callback(context_, nullptr, nullptr);
    // Requests are cancelled while their context still exists.
    outputs_.clear();
    inputs_.clear();
    apps_.clear();
    listeners_.clear();
    for (DefaultDevice* device : {&output_, &input_}) {
        if (device->request.running) {
            pa_operation_cancel(device->request.running);
            pa_operation_unref(device->request.running);
        }
        *device = {};
    }
    if (context_) {
        pa_context_set_subscribe_callback(context_, nullptr, nullptr);
        pa_context_disconnect(context_);
        pa_context_unref(context_);
    }
    context_ = nullptr;
    ready_ = false;
}

int Audio::timeout() const {
    if (!retryAt_) return -1;
    const auto left = std::chrono::ceil<std::chrono::milliseconds>(*retryAt_ - Clock::now());
    return std::max(0, static_cast<int>(left.count()));
}

void Audio::update() {
    if (!retryAt_ || Clock::now() < *retryAt_) return;
    retryAt_.reset();
    const Lock lock(loop_);
    connect();
}

bool Audio::collect() {
    if (!loop_) return false;
    std::uint64_t count = 0;
    [[maybe_unused]] const ssize_t read = ::read(wake_, &count, sizeof count);

    const Lock lock(loop_);
    if (ready_) failures_ = 0;
    if (lost_) {
        lost_ = false;
        // Only the first of a series is worth a line in the log.
        if (failures_ == 0) {
            const int error = context_ ? pa_context_errno(context_) : PA_ERR_INTERNAL;
            std::fprintf(stderr, "warning: audio: %s; trying again\n", pa_strerror(error));
        }
        disconnect();
        // 1, 2, 4, 8, then every 15 seconds.
        retryAt_ = Clock::now() + std::min(std::chrono::seconds(1 << std::min(failures_, 4)),
                                           std::chrono::seconds(15));
        ++failures_;
    }
    AudioState now = snapshot();
    if (now == state_) return false;
    state_ = std::move(now);
    return true;
}

AudioState Audio::snapshot() const {
    AudioState state;
    state.connected = ready_;
    for (const auto& [from, into] :
         {std::pair{&outputs_, &state.outputs}, std::pair{&inputs_, &state.inputs}}) {
        for (const auto& [index, node] : *from) {
            into->push_back({index, node->name, node->label, levelOf(node->volume), node->muted});
        }
    }
    for (const auto& [index, node] : apps_) {
        state.apps.push_back({index, node->label, levelOf(node->volume), node->muted, node->icon, node->binary, node->pid, node->application});
    }
    for (const auto& [index, listener] : listeners_) {
        // Only microphones are among the inputs: what records the sound of the speakers is no listener.
        const auto source = inputs_.find(listener.source);
        if (listener.paused || source == inputs_.end()) continue;
        state.listeners.push_back(listener.who);
        state.listeners.back().muted = source->second->muted;
    }
    state.defaultOutput = output_.name;
    state.defaultInput = input_.name;
    return state;
}

void Audio::setLevel(const AudioTarget& target, float level) {
    if (!loop_) return;
    const Lock lock(loop_);
    if (Node* node = find(target)) apply(*node, std::clamp(level, 0.0f, 1.0f));
}

void Audio::step(const AudioTarget& target, int percent) {
    if (!loop_) return;
    const Lock lock(loop_);
    Node* node = find(target);
    if (!node) return;
    // Asking for more unmutes, even at the top.
    if (percent > 0 && node->muted) {
        node->muted = false;
        sendMute(*node);
        notify();
    }
    apply(*node, steppedLevel(levelOf(node->volume), percent));
}

void Audio::toggleMute(const AudioTarget& target) {
    if (!loop_) return;
    const Lock lock(loop_);
    Node* node = find(target);
    if (!node) return;
    node->muted = !node->muted;
    sendMute(*node);
    notify();
}

void Audio::apply(Node& node, float level) {
    const float before = levelOf(node.volume);
    const auto raw = static_cast<pa_volume_t>(std::lround(level * PA_VOLUME_NORM));
    // Scaling from the last audible volume keeps the balance even through 0%.
    pa_cvolume next = node.balance.channels == node.volume.channels ? node.balance : node.volume;
    if (!pa_cvolume_scale(&next, raw)) return;
    if (level > before + 0.001f && node.muted) {
        node.muted = false;
        sendMute(node);
        notify();
    }
    if (pa_cvolume_equal(&next, &node.volume)) return;
    node.volume = next;
    if (raw > 0) node.balance = next;
    sendVolume(node);
    notify();
}

void Audio::sendVolume(Node& node) {
    if (node.volumeRequest.running) {
        node.volumeRequest.again = true;
        return;
    }
    pa_operation* operation = nullptr;
    switch (node.kind) {
        case AudioTarget::Kind::Output:
            operation = pa_context_set_sink_volume_by_index(context_, node.index, &node.volume,
                                                            onVolumeSent, &node);
            break;
        case AudioTarget::Kind::Input:
            operation = pa_context_set_source_volume_by_index(context_, node.index, &node.volume,
                                                              onVolumeSent, &node);
            break;
        case AudioTarget::Kind::App:
            operation = pa_context_set_sink_input_volume(context_, node.index, &node.volume,
                                                         onVolumeSent, &node);
            break;
    }
    node.volumeRequest.running = operation;
}

void Audio::sendMute(Node& node) {
    if (node.muteRequest.running) {
        node.muteRequest.again = true;
        return;
    }
    pa_operation* operation = nullptr;
    switch (node.kind) {
        case AudioTarget::Kind::Output:
            operation = pa_context_set_sink_mute_by_index(context_, node.index, node.muted,
                                                          onMuteSent, &node);
            break;
        case AudioTarget::Kind::Input:
            operation = pa_context_set_source_mute_by_index(context_, node.index, node.muted,
                                                            onMuteSent, &node);
            break;
        case AudioTarget::Kind::App:
            operation = pa_context_set_sink_input_mute(context_, node.index, node.muted,
                                                       onMuteSent, &node);
            break;
    }
    node.muteRequest.running = operation;
}

void Audio::useDevice(AudioTarget::Kind kind, const std::string& name) {
    if (!loop_) return;
    const Lock lock(loop_);
    DefaultDevice& device = kind == AudioTarget::Kind::Output ? output_ : input_;
    if (!ready_ || device.name == name) return;
    device.name = name;
    sendDefault(kind);
    notify();
}

void Audio::sendDefault(AudioTarget::Kind kind) {
    const bool output = kind == AudioTarget::Kind::Output;
    DefaultDevice& device = output ? output_ : input_;
    if (device.request.running) {
        device.request.again = true;
        return;
    }
    device.request.running =
        output ? pa_context_set_default_sink(context_, device.name.c_str(), onOutputSent, this)
               : pa_context_set_default_source(context_, device.name.c_str(), onInputSent, this);
}

// Asks how things really are after a change.
void Audio::refresh(const Node& node) {
    switch (node.kind) {
        case AudioTarget::Kind::Output:
            forget(pa_context_get_sink_info_by_index(context_, node.index, onSink, this));
            break;
        case AudioTarget::Kind::Input:
            forget(pa_context_get_source_info_by_index(context_, node.index, onSource, this));
            break;
        case AudioTarget::Kind::App:
            forget(pa_context_get_sink_input_info(context_, node.index, onStream, this));
            break;
    }
}

Audio::Nodes& Audio::nodes(AudioTarget::Kind kind) {
    if (kind == AudioTarget::Kind::Output) return outputs_;
    return kind == AudioTarget::Kind::Input ? inputs_ : apps_;
}

Audio::Node* Audio::find(const AudioTarget& target) {
    if (!ready_) return nullptr;
    Nodes& list = nodes(target.kind);
    if (target.kind == AudioTarget::Kind::App) {
        const auto found = list.find(target.index);
        return found == list.end() ? nullptr : found->second.get();
    }
    const std::string& name = target.kind == AudioTarget::Kind::Output ? output_.name : input_.name;
    for (const auto& [index, node] : list) {
        if (node->name == name) return node.get();
    }
    return nullptr;
}

Audio::Node& Audio::node(AudioTarget::Kind kind, std::uint32_t index) {
    std::unique_ptr<Node>& slot = nodes(kind)[index];
    if (!slot) {
        slot = std::make_unique<Node>();
        slot->audio = this;
        slot->kind = kind;
        slot->index = index;
    }
    return *slot;
}

void Audio::notify() {
    const std::uint64_t one = 1;
    [[maybe_unused]] const ssize_t written = write(wake_, &one, sizeof one);
}

void Audio::onContext(pa_context* context, void* data) {
    auto& audio = *static_cast<Audio*>(data);
    const pa_context_state_t state = pa_context_get_state(context);
    if (state == PA_CONTEXT_FAILED || state == PA_CONTEXT_TERMINATED) {
        audio.ready_ = false;
        audio.lost_ = true;
        audio.notify();
        return;
    }
    if (state != PA_CONTEXT_READY) return;

    audio.ready_ = true;
    // Listen first, then ask, so nothing slips through in between.
    pa_context_set_subscribe_callback(context, onEvent, data);
    const auto mask = static_cast<pa_subscription_mask_t>(
        PA_SUBSCRIPTION_MASK_SINK | PA_SUBSCRIPTION_MASK_SOURCE |
        PA_SUBSCRIPTION_MASK_SINK_INPUT | PA_SUBSCRIPTION_MASK_SOURCE_OUTPUT | PA_SUBSCRIPTION_MASK_SERVER);
    forget(pa_context_subscribe(context, mask, nullptr, nullptr));
    forget(pa_context_get_server_info(context, onServer, data));
    forget(pa_context_get_sink_info_list(context, onSink, data));
    forget(pa_context_get_source_info_list(context, onSource, data));
    forget(pa_context_get_sink_input_info_list(context, onStream, data));
    forget(pa_context_get_source_output_info_list(context, onListener, data));
    audio.notify();
}

void Audio::onEvent(pa_context* context, pa_subscription_event_type_t event, std::uint32_t index,
                    void* data) {
    auto& audio = *static_cast<Audio*>(data);
    const auto facility = event & PA_SUBSCRIPTION_EVENT_FACILITY_MASK;
    const bool removed =
        (event & PA_SUBSCRIPTION_EVENT_TYPE_MASK) == PA_SUBSCRIPTION_EVENT_REMOVE;

    if (facility == PA_SUBSCRIPTION_EVENT_SERVER) {
        forget(pa_context_get_server_info(context, onServer, data));
        return;
    }
    if (facility == PA_SUBSCRIPTION_EVENT_SOURCE_OUTPUT) {
        if (!removed) forget(pa_context_get_source_output_info(context, index, onListener, data));
        else if (audio.listeners_.erase(index)) audio.notify();
        return;
    }
    AudioTarget::Kind kind;
    if (facility == PA_SUBSCRIPTION_EVENT_SINK) {
        kind = AudioTarget::Kind::Output;
    } else if (facility == PA_SUBSCRIPTION_EVENT_SOURCE) {
        kind = AudioTarget::Kind::Input;
    } else if (facility == PA_SUBSCRIPTION_EVENT_SINK_INPUT) {
        kind = AudioTarget::Kind::App;
    } else {
        return;
    }
    if (removed) {
        if (audio.nodes(kind).erase(index)) audio.notify();
        return;
    }
    if (kind == AudioTarget::Kind::Output) {
        forget(pa_context_get_sink_info_by_index(context, index, onSink, data));
    } else if (kind == AudioTarget::Kind::Input) {
        forget(pa_context_get_source_info_by_index(context, index, onSource, data));
    } else {
        forget(pa_context_get_sink_input_info(context, index, onStream, data));
    }
}

void Audio::onServer(pa_context*, const pa_server_info* info, void* data) {
    if (!info) return;
    auto& audio = *static_cast<Audio*>(data);
    if (!audio.output_.request.running)
        audio.output_.name = info->default_sink_name ? info->default_sink_name : "";
    if (!audio.input_.request.running)
        audio.input_.name = info->default_source_name ? info->default_source_name : "";
    audio.notify();
}

// The three listings end with a call without information, and report something
// that has just vanished the same way.
void Audio::onSink(pa_context*, const pa_sink_info* info, int end, void* data) {
    if (end != 0 || !info) return;
    auto& audio = *static_cast<Audio*>(data);
    Node& node = audio.node(AudioTarget::Kind::Output, info->index);
    node.name = info->name ? info->name : "";
    node.label = info->description ? info->description : node.name;
    if (!node.volumeRequest.running) {
        node.volume = info->volume;
        if (pa_cvolume_max(&info->volume) > PA_VOLUME_MUTED) node.balance = info->volume;
    }
    if (!node.muteRequest.running) node.muted = info->mute != 0;
    audio.notify();
}

void Audio::onSource(pa_context*, const pa_source_info* info, int end, void* data) {
    if (end != 0 || !info) return;
    // Monitors repeat what an output plays; they are not microphones.
    if (info->monitor_of_sink != PA_INVALID_INDEX) return;
    auto& audio = *static_cast<Audio*>(data);
    Node& node = audio.node(AudioTarget::Kind::Input, info->index);
    node.name = info->name ? info->name : "";
    node.label = info->description ? info->description : node.name;
    if (!node.volumeRequest.running) {
        node.volume = info->volume;
        if (pa_cvolume_max(&info->volume) > PA_VOLUME_MUTED) node.balance = info->volume;
    }
    if (!node.muteRequest.running) node.muted = info->mute != 0;
    audio.notify();
}

void Audio::onStream(pa_context* context, const pa_sink_input_info* info, int end, void* data) {
    if (end != 0 || !info) return;
    // Short notification sounds, and streams without a volume to change.
    const char* role = pa_proplist_gets(info->proplist, PA_PROP_MEDIA_ROLE);
    if ((role && std::string_view(role) == "event") || !info->has_volume ||
        !info->volume_writable)
        return;
    auto& audio = *static_cast<Audio*>(data);
    Node& node = audio.node(AudioTarget::Kind::App, info->index);
    // What the stream says about its app; some (Java's) say nothing, and the client has it.
    const auto take = [&](const char* name, std::string& into) {
        if (const char* value = pa_proplist_gets(info->proplist, name); value && *value) into = value;
    };
    // (The variable makes a stream look as bare as Java's, for testing the client lookup.)
    if (!std::getenv("NEWSHELL_BARE_STREAMS")) {
        take(PA_PROP_APPLICATION_ICON_NAME, node.icon);
        take(PA_PROP_APPLICATION_PROCESS_BINARY, node.binary);
        take(PA_PROP_APPLICATION_NAME, node.application);
        if (const char* pid = pa_proplist_gets(info->proplist, PA_PROP_APPLICATION_PROCESS_ID); pid && *pid)
            node.pid = std::atoi(pid);
    }
    node.title = info->name ? info->name : "";
    node.client = info->client;
    node.label = streamName(node.application, node.title);
    if (node.application.empty() && node.client != PA_INVALID_INDEX && !node.clientAsked) {
        node.clientAsked = true;
        forget(pa_context_get_client_info(context, node.client, onClient, data));
    }
    if (!node.volumeRequest.running) {
        node.volume = info->volume;
        if (pa_cvolume_max(&info->volume) > PA_VOLUME_MUTED) node.balance = info->volume;
    }
    if (!node.muteRequest.running) node.muted = info->mute != 0;
    audio.notify();
}

// What records. Level meters and sound effects have the microphone open all the time without anyone listening.
void Audio::onListener(pa_context*, const pa_source_output_info* info, int end, void* data) {
    if (end != 0 || !info) return;
    auto& audio = *static_cast<Audio*>(data);
    const auto take = [&](const char* name) -> std::string {
        const char* value = pa_proplist_gets(info->proplist, name);
        return value ? value : "";
    };
    Listener listener{{take(PA_PROP_APPLICATION_NAME), take(PA_PROP_APPLICATION_PROCESS_BINARY), take(PA_PROP_APPLICATION_ID), false}, info->source, info->corked != 0};
    std::string all = listener.who.application + " " + listener.who.binary + " " + listener.who.id;
    for (char& c : all) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    const bool meter = info->resample_method && std::string_view(info->resample_method) == "peaks";
    bool helper = false;
    for (const char* name : {"easyeffects", "easy effects", "noisetorch", "pavucontrol", "volume control", "pwvucontrol"}) helper |= all.find(name) != std::string::npos;
    if (meter || helper) {
        if (audio.listeners_.erase(info->index)) audio.notify();
        return;
    }
    if (listener.who.application.empty() && info->name) listener.who.application = info->name;
    audio.listeners_[info->index] = std::move(listener);
    audio.notify();
}

// A client's own details, for streams that carry none: "java" for a Java game's.
void Audio::onClient(pa_context*, const pa_client_info* info, int end, void* data) {
    if (end != 0 || !info) return;
    auto& audio = *static_cast<Audio*>(data);
    const auto take = [&](const char* name) -> std::string {
        const char* value = pa_proplist_gets(info->proplist, name);
        return value ? value : "";
    };
    std::string application = take(PA_PROP_APPLICATION_NAME);
    if (application.empty() && info->name) application = info->name;
    bool changed = false;
    for (auto& [index, slot] : audio.nodes(AudioTarget::Kind::App)) {
        Node& node = *slot;
        if (node.client != info->index || !node.application.empty()) continue;
        node.application = application;
        if (node.icon.empty()) node.icon = take(PA_PROP_APPLICATION_ICON_NAME);
        if (node.binary.empty()) node.binary = take(PA_PROP_APPLICATION_PROCESS_BINARY);
        if (node.pid == 0) node.pid = std::atoi(take(PA_PROP_APPLICATION_PROCESS_ID).c_str());
        node.label = streamName(node.application, node.title);
        changed = true;
    }
    if (changed) audio.notify();
}

void Audio::onVolumeSent(pa_context*, int, void* data) {
    Node& node = *static_cast<Node*>(data);
    forget(node.volumeRequest.running);
    node.volumeRequest.running = nullptr;
    if (node.volumeRequest.again) {
        node.volumeRequest.again = false;
        node.audio->sendVolume(node);
    } else {
        node.audio->refresh(node);
    }
}

void Audio::onMuteSent(pa_context*, int, void* data) {
    Node& node = *static_cast<Node*>(data);
    forget(node.muteRequest.running);
    node.muteRequest.running = nullptr;
    if (node.muteRequest.again) {
        node.muteRequest.again = false;
        node.audio->sendMute(node);
    } else {
        node.audio->refresh(node);
    }
}

void Audio::onOutputSent(pa_context* context, int, void* data) {
    auto& audio = *static_cast<Audio*>(data);
    Request& request = audio.output_.request;
    forget(request.running);
    request.running = nullptr;
    if (request.again) {
        request.again = false;
        audio.sendDefault(AudioTarget::Kind::Output);
    } else {
        forget(pa_context_get_server_info(context, onServer, data));
    }
}

void Audio::onInputSent(pa_context* context, int, void* data) {
    auto& audio = *static_cast<Audio*>(data);
    Request& request = audio.input_.request;
    forget(request.running);
    request.running = nullptr;
    if (request.again) {
        request.again = false;
        audio.sendDefault(AudioTarget::Kind::Input);
    } else {
        forget(pa_context_get_server_info(context, onServer, data));
    }
}
