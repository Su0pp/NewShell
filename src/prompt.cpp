#include "prompt.hpp"

#include <algorithm>
#include <cstring>

#include "app.hpp"

Prompt::Prompt(App& app, wl_output* output, std::string outputName)
    : LayerWindow(app, output, ZWLR_LAYER_SHELL_V1_LAYER_OVERLAY, "newshell-prompt"), outputName_(std::move(outputName)) {
    place(everyEdge);
    takeKeyboard(true);
    present_.setTarget(1.0f);
    changed();
    map();
}

Prompt::~Prompt() {
    wipe();
}

void Prompt::wipe() {
    if (!answer_.empty()) explicit_bzero(answer_.data(), answer_.size());
    answer_.clear();
}

void Prompt::close() {
    if (!open_) return;
    open_ = false;
    wipe();
    present_.setTarget(0.0f);
    takeKeyboard(false);
    requestRedraw();
}

void Prompt::reopen() {
    if (open_) return;
    open_ = true;
    present_.setTarget(1.0f);
    takeKeyboard(true);
    changed();
}

void Prompt::changed() {
    const Polkit::Request* request = app_.polkit() ? app_.polkit()->current() : nullptr;
    if (!request) return;
    if (request->cookie != cookie_) {
        cookie_ = request->cookie;
        failures_ = request->failures;
        revealed_ = false;
        wipe();
    } else if (request->failures != failures_) {
        failures_ = request->failures;
        shake_.jump(34.0f);
        shake_.setTarget(0.0f);
    }
    requestRedraw();
}

void Prompt::dismiss() {
    if (open_ && app_.polkit()) app_.polkit()->cancel();
}

void Prompt::submit() {
    Polkit* polkit = app_.polkit();
    const Polkit::Request* request = polkit ? polkit->current() : nullptr;
    if (!request) return;
    if (request->state == Polkit::Request::State::Stopped) {
        polkit->retry();
    } else if (request->state == Polkit::Request::State::Asking && !answer_.empty()) {
        polkit->respond(answer_);
    }
    requestRedraw();
}

void Prompt::typed(const KeyPress& press) {
    if (!open_) return;
    const Polkit::Request* request = app_.polkit() ? app_.polkit()->current() : nullptr;
    if (!request || request->state == Polkit::Request::State::Checking) return;
    switch (press.kind) {
        case KeyPress::Kind::Text:
            if (answer_.size() + press.text.size() <= 512) answer_ += press.text;
            break;
        case KeyPress::Kind::Backspace:
            if (answer_.empty()) break;
            if (press.ctrl) {
                wipe();
            } else {
                std::size_t at = answer_.size();
                while (at > 0 && (static_cast<unsigned char>(answer_[--at]) & 0xc0) == 0x80) {}
                explicit_bzero(answer_.data() + at, answer_.size() - at);
                answer_.resize(at);
            }
            break;
        case KeyPress::Kind::Paste:
            if (Input* input = app_.input()) {
                std::string pasted = input->clipboardText();
                if (const std::size_t end = pasted.find_first_of("\r\n"); end != std::string::npos) pasted.resize(end);
                if (answer_.size() + pasted.size() <= 512) answer_ += pasted;
                if (!pasted.empty()) explicit_bzero(pasted.data(), pasted.size());
            }
            break;
        case KeyPress::Kind::Enter: submit(); return;
        default: return;
    }
    requestRedraw();
}

void Prompt::pointerButton(bool pressed) {
    if (!open_) return;
    if (pressed) {
        ui_.press();
    } else {
        switch (ui_.release().kind) {
            case ControlKind::PromptCancel: dismiss(); return;
            case ControlKind::PromptAccept: submit(); return;
            case ControlKind::PromptReveal: revealed_ = !revealed_; break;
            case ControlKind::PromptUser:
                wipe();
                if (app_.polkit()) app_.polkit()->nextUser();
                break;
            default: break;
        }
    }
    requestRedraw();
}

Scene Prompt::layout(Renderer& renderer) {
    const Polkit::Request* request = open_ && app_.polkit() ? app_.polkit()->current() : nullptr;
    if (request) {
        shown_ = {};
        shown_.message = request->message;
        shown_.command = request->command;
        shown_.action = request->action;
        shown_.user = request->users[request->user].name;
        shown_.canSwitch = request->users.size() > 1;
        if (!request->icon.empty()) shown_.icon = app_.icons().named(request->icon);
        shown_.checking = request->state == Polkit::Request::State::Checking;
        shown_.stopped = request->state == Polkit::Request::State::Stopped;
        shown_.error = request->error;
        shown_.info = request->info;
        std::string prompt = request->prompt;
        while (!prompt.empty() && (prompt.back() == ' ' || prompt.back() == ':')) prompt.pop_back();
        shown_.prompt = prompt.empty() ? "Password" : prompt;
        shown_.typed = static_cast<int>(
            std::ranges::count_if(answer_, [](unsigned char c) { return (c & 0xc0) != 0x80; }));
        shown_.canReveal = !request->visible;
        if (revealed_ || request->visible) shown_.text = answer_;
        shown_.revealed = revealed_;
        shown_.capsLock = app_.input() && app_.input()->capsLock();
        shown_.messageLines = renderer.textLines(shown_.message, promptMessageStyle(), promptTextWidth);
        if (!shown_.command.empty())
            shown_.commandLines = renderer.textLines(shown_.command, promptCommandStyle(), promptTextWidth - 24);
    }
    shown_.present = present_.value();
    shown_.shake = shake_.value();
    Scene scene = layoutPrompt(static_cast<float>(width_), static_cast<float>(height_), shown_, ui_);
    if (!shown_.text.empty()) explicit_bzero(shown_.text.data(), shown_.text.size());
    shown_.text.clear();
    return scene;
}

