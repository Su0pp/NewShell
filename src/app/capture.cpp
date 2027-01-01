// Pictures of the screen: the colour picker, screenshots, recording, and what an app may see.
#include "../app.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <format>
#include <utility>

#include "../settings.hpp"

void App::watchCapture() {
    loop_.before([this] { tickPicker(); });
    loop_.wait([this] { return captureWait(); });
    loop_.wait([this] { return windowCapture_ ? windowCapture_->timeout() : -1; });
    loop_.wait([this] { return shareWait(); });
    const auto asked = [this] {
        if (!shareServer_) return;
        if (std::optional<share::Request> request = shareServer_->process()) beginShare(std::move(*request));
    };
    loop_.watch([this] { return Loop::Watch{shareServer_ ? shareServer_->fd() : -1}; }, asked);
    loop_.watch([this] { return Loop::Watch{shareServer_ ? shareServer_->clientFd() : -1}; }, asked);
    loop_.after([this] {
        tickShare();
        tickWindowPictures();
        tickCapture();
    });
}

// Pictures of windows go to whoever shows them.
void App::tickWindowPictures() {
    if (!windowCapture_) return;
    windowCapture_->tick();
    std::vector<WindowCapture::Result> pictures = windowCapture_->take();
    if (overview_ && !pictures.empty()) overview_->capturesArrived(std::move(pictures));
    else if (share_ && !pictures.empty()) share_->capturesArrived(pictures);
    else if (!pictures.empty())
        for (auto& output : outputs_)
            if (output->dock) output->dock->capturesArrived(pictures);
    const bool previews = std::ranges::any_of(outputs_, [](const auto& output) { return output->dock && output->dock->previewing(); });
    if (!overview_ && !backdropCapture_ && !share_ && !previews) windowCapture_->trim();  // the GPU memory goes back
}

void App::openPicker() {
    if (picking()) {
        pickerDone_ = true;
        return;
    }
    if (!screencopy_ || !shm_) {
        showOsd({OsdEvent::Kind::Card, "\U000F020A", "Cannot pick colours", "The compositor has no wlr-screencopy", 0, false, false});
        return;
    }
    bool popups = panel_ || launcher_ || switcher_ || overview_ || song_;
    for (const auto& output : outputs_)
        if (output->bar && output->bar->popupOpen()) popups = true;
    overview_.reset();
    backdropCapture_.reset();
    capture_.reset();
    clearForFullScreen();
    osd_.reset();
    pickWaiting_ = true;
    // As for a screenshot: popups on their way out are not part of the picture.
    pickAt_ = std::chrono::steady_clock::now() + std::chrono::milliseconds(popups ? 320 : 0);
}

void App::tickPicker() {
    const auto now = std::chrono::steady_clock::now();
    if (pickerDone_) {
        pickerDone_ = pickWaiting_ = pickBlank_ = false;
        pickFrames_.clear();
        pickers_.clear();
        return;
    }
    if (pickWaiting_ && now >= pickAt_) {
        pickWaiting_ = false;
        for (const auto& output : outputs_) pickers_.push_back(std::make_unique<Picker>(*this, output->handle, output->name));
        pickBlank_ = true;
        pickAt_ = now + std::chrono::milliseconds(150);  // for the cursor to be gone
        return;
    }
    if (pickBlank_ && now >= pickAt_) {
        pickBlank_ = false;
        for (const auto& output : outputs_)
            pickFrames_.emplace_back(output->name, std::make_unique<OutputCapture>(shm_, shmFormats_, screencopy_, output->handle));
        pickAt_ = now + std::chrono::milliseconds(1500);
    }
    if (pickFrames_.empty()) return;
    // All of them together, so that no monitor shows another's picker.
    if (now < pickAt_ && !std::ranges::all_of(pickFrames_, [](const auto& frame) { return frame.second->finished(); })) return;
    for (const auto& [name, frame] : pickFrames_) {
        if (!frame->finished() || !frame->frame().data) continue;
        const OutputCapture::Frame& f = frame->frame();
        std::shared_ptr<Image> picture = capture::toImage(f.data, f.width, f.height, f.stride, f.format, f.flipped, 16384, newImageId(), 1);
        for (const auto& picker : pickers_)
            if (picture && picker->outputName() == name) picker->show(std::move(picture));
    }
    pickFrames_.clear();
    std::erase_if(pickers_, [](const auto& picker) { return picker->hidesCursor(); });  // got no picture
    if (pickers_.empty()) showOsd({OsdEvent::Kind::Card, "\U000F020A", "Could not capture the screen", "", 0, false, false});
}

void App::pickedColour(const Colour& colour) {
    if (pickerDone_) return;
    const std::string written = colour.written(Settings::get().colorFormat());
    launchCommand({"wl-copy", "--", written});
    LauncherPrefs().recordColour(colour.hex());
    std::fprintf(stderr, "picked %s\n", colour.hex().c_str());
    OsdEvent event{};
    event.title = written;
    event.subtitle = "Copied";
    event.swatch = theme::Color{static_cast<float>(colour.r) / 255.0f, static_cast<float>(colour.g) / 255.0f, static_cast<float>(colour.b) / 255.0f, 1.0f};
    showOsd(event);
    pickerDone_ = true;
}

void App::toggleRecording() {
    if (recorder_) recorder_->look();  // one started from a key binding of its own counts too
    if (recording()) stopRecording();
    else openCapture(true);
}

void App::stopRecording() {
    if (recorder_) recorder_->stop();
}

std::optional<int> App::recordingSeconds() const {
    if (!recording()) return std::nullopt;
    return recorder_->seconds();
}

void App::openCapture(bool record) {
    if (scroll_) {
        scroll_->finish();  // the key again: that was the end of the page
        return;
    }
    if (capture_ && capture_->isOpen()) {
        capture_->close();  // the key again: a change of mind
        return;
    }
    if (pendingShot_) {
        // Waiting out a delay: pressed again, so it is called off.
        const bool wasRecording = pendingShot_->request.record;
        pendingShot_.reset();
        liveShot_.reset();
        showOsd({OsdEvent::Kind::Card, "\U000F0100", wasRecording ? "Recording cancelled" : "Screenshot cancelled", "", 0, false, false});
        return;
    }
    if (freeze_ || freezeWaiting_) {
        freeze_.reset();
        freezeWaiting_ = false;
        return;
    }
    if (!screencopy_ || !shm_) {
        showOsd({OsdEvent::Kind::Card, "\U000F0100", "Cannot take screenshots",
                 "The compositor has no wlr-screencopy", 0, false, false});
        return;
    }
    if (recorder_) recorder_->look();  // for the button: it starts a recording, or ends the one there is
    Output* chosen = focusedOutput();
    if (!chosen) return;
    bool popups = panel_ || launcher_ || switcher_ || overview_ || song_;
    for (const auto& output : outputs_)
        if (output->bar && output->bar->popupOpen()) popups = true;
    overview_.reset();
    backdropCapture_.reset();
    capture_.reset();
    clearForFullScreen();
    osd_.reset();  // not in the picture
    freezeOutput_ = chosen->name;
    freezeRecord_ = record;
    freezeWaiting_ = true;
    // Popups close with an animation: wait until it is over, or they are in the picture.
    freezeAt_ = std::chrono::steady_clock::now() + (popups ? std::chrono::milliseconds(320) : std::chrono::milliseconds(0));
}

void App::finishCaptureFreeze() {
    std::unique_ptr<OutputCapture> done = std::move(freeze_);
    if (!done || !done->finished() || !done->frame().data) {
        showOsd({OsdEvent::Kind::Card, "\U000F0100", "Could not capture the screen", "", 0, false, false});
        return;
    }
    const OutputCapture::Frame& frame = done->frame();
    std::shared_ptr<Image> picture = capture::toImage(frame.data, frame.width, frame.height, frame.stride, frame.format,
                                                      frame.flipped, 16384, newImageId(), 1);
    Output* chosen = nullptr;
    for (auto& output : outputs_) {
        if (output->name == freezeOutput_) chosen = output.get();
    }
    if (!picture || !chosen || lock_) {
        showOsd({OsdEvent::Kind::Card, "\U000F0100", "Could not capture the screen", "", 0, false, false});
        return;
    }
    // The windows on show on this monitor, topmost first, in the monitor's own coordinates.
    std::vector<CaptureWindow> windows;
    if (wm_) {
        std::string active;
        for (const WindowManager::Space& space : wm_->spaces())
            if (space.active && space.monitor == freezeOutput_) active = space.name;
        int originX = 0, originY = 0;
        for (const WindowManager::Screen& screen : wm_->screens())
            if (screen.name == freezeOutput_) {
                originX = screen.x;
                originY = screen.y;
            }
        std::vector<WindowManager::Client> clients = wm_->clients(true);
        std::ranges::stable_sort(clients, [](const WindowManager::Client& a, const WindowManager::Client& b) {
            if (a.floating != b.floating) return a.floating;
            return a.focusOrder < b.focusOrder;
        });
        for (const WindowManager::Client& client : clients) {
            if (!client.placed || client.monitor != freezeOutput_ || client.workspace != active || client.width <= 0 || client.height <= 0) continue;
            windows.push_back({client.title.empty() ? client.appId : client.title,
                               {static_cast<float>(client.x - originX), static_cast<float>(client.y - originY),
                                static_cast<float>(client.width), static_cast<float>(client.height)}});
        }
    }
    capture_ = std::make_unique<CaptureOverlay>(*this, chosen->handle, chosen->name, std::move(picture), std::move(windows), freezeRecord_);
}

void App::announceShot(const shot::Saved& saved) {
    if (!saved.error.empty()) {
        showOsd({OsdEvent::Kind::Card, "\U000F0100", "Screenshot failed", saved.error, 0, false, false});
        return;
    }
    std::string title = saved.saved && saved.copied ? "Screenshot saved and copied"
                        : saved.saved               ? "Screenshot saved"
                                                    : "Screenshot copied";
    std::string name = saved.path.empty() ? std::string{} : saved.path.substr(saved.path.find_last_of('/') + 1);
    showOsd({OsdEvent::Kind::Card, "\U000F0100", title, name, 0, false, true});
}

void App::deliverShot(const Image& picture, const CaptureOverlay::Request& request) {
    if (request.surfaceWidth <= 0) return;
    const float scale = static_cast<float>(picture.size) / request.surfaceWidth;
    const Rect& a = request.area;
    const int x = static_cast<int>(std::lround(a.x * scale)), y = static_cast<int>(std::lround(a.y * scale));
    const int w = static_cast<int>(std::lround(a.width * scale)), h = static_cast<int>(std::lround(a.height * scale));
    if (request.ocr) {
        const shot::OcrStart start = shot::ocrStart(picture, x, y, w, h, request.marks, scale);
        if (start.out.empty()) {
            showOsd({OsdEvent::Kind::Card, "\U000F113D", "Cannot read the text", start.error, 0, false, false});
            return;
        }
        ocrOut_ = start.out;
        ocrDeadline_ = std::chrono::steady_clock::now() + std::chrono::seconds(60);
        ocrNext_ = std::chrono::steady_clock::now() + std::chrono::milliseconds(150);
        return;
    }
    announceShot(shot::write(picture, x, y, w, h, request.copy, request.save, request.marks, scale));
}

void App::tickOcr() {
    if (ocrOut_.empty()) return;
    const auto now = std::chrono::steady_clock::now();
    if (now < ocrNext_) return;
    ocrNext_ = now + std::chrono::milliseconds(150);
    const shot::OcrResult result = shot::ocrPoll(ocrOut_);
    if (!result.done) {
        if (now >= ocrDeadline_) {
            ocrOut_.clear();
            showOsd({OsdEvent::Kind::Card, "\U000F113D", "Reading the text took too long", "", 0, false, false});
        }
        return;
    }
    ocrOut_.clear();
    if (!result.error.empty()) {
        showOsd({OsdEvent::Kind::Card, "\U000F113D", "Cannot read the text", result.error, 0, false, false});
        return;
    }
    // The first line is what the card shows.
    std::string first;
    std::size_t letters = 0;
    for (const char c : result.text)
        if (!std::isspace(static_cast<unsigned char>(c))) ++letters;
    for (const char c : result.text) {
        if (c == '\n' && !first.empty()) break;
        if (c != '\n') first += c;
    }
    if (first.size() > 80) {
        std::size_t cut = 80;
        while (cut > 0 && (static_cast<unsigned char>(first[cut]) & 0xc0) == 0x80) --cut;  // not inside a character
        first = first.substr(0, cut) + "…";
    }
    if (letters == 0) showOsd({OsdEvent::Kind::Card, "\U000F113D", "No text found", "", 0, false, false});
    else showOsd({OsdEvent::Kind::Card, "\U000F113D", "Text copied", first, 0, false, true});
}

void App::startScroll(const CaptureOverlay::Request& request, const std::string& output, const std::shared_ptr<const Image>& frozen) {
    wl_output* handle = nullptr;
    for (const auto& one : outputs_)
        if (one->name == output) handle = one->handle;
    if (!handle || !frozen || frozen->pixels.empty() || request.surfaceWidth <= 0) return;
    if (scrollSaved_.valid()) {
        showOsd({OsdEvent::Kind::Card, "\U000F0100", "The last one is still being saved", "", 0, false, false});
        return;
    }
    ScrollCapture::Request wanted;
    wanted.area = request.area;
    wanted.surfaceWidth = request.surfaceWidth;
    wanted.surfaceHeight = request.surfaceHeight;
    wanted.copy = request.copy;
    wanted.save = request.save;
    scroll_ = std::make_unique<ScrollCapture>(
        *this, handle, output, wanted, *frozen,
        [this, handle] { return std::make_unique<OutputCapture>(shm_, shmFormats_, screencopy_, handle); }, virtualPointers_);
}

void App::tickScroll() {
    if (scroll_) {
        scroll_->tick();
        if (scroll_->cancelled()) {
            scroll_.reset();
        } else if (scroll_->done()) {
            const std::shared_ptr<Image> picture = scroll_->take();
            const bool copy = scroll_->request().copy, save = scroll_->request().save;
            scroll_.reset();
            // A long page takes seconds to pack, and the shell goes on meanwhile.
            scrollSaved_ = std::async(std::launch::async, [picture, copy, save] {
                return shot::write(*picture, 0, 0, picture->size, picture->height ? picture->height : picture->size, copy, save);
            });
            showOsd({OsdEvent::Kind::Card, "\U000F0100", "Saving the page", std::format("{} \u00d7 {}", picture->size, picture->height ? picture->height : picture->size), 0, false, true});
        }
    }
    if (scrollSaved_.valid() && scrollSaved_.wait_for(std::chrono::seconds(0)) == std::future_status::ready) announceShot(scrollSaved_.get());
}

void App::carryOutShot(const CaptureOverlay::Request& request, const std::shared_ptr<const Image>& frozen) {
    if (request.scroll) {
        startScroll(request, capture_ ? capture_->outputName() : freezeOutput_, frozen);
        return;
    }
    if (request.record && request.delay <= 0) {
        startRecording(request, capture_ ? capture_->outputName() : freezeOutput_);
        return;
    }
    if (request.delay <= 0) {
        if (frozen) deliverShot(*frozen, request);
        return;
    }
    PendingShot pending;
    pending.request = request;
    pending.output = capture_ ? capture_->outputName() : freezeOutput_;
    pending.at = std::chrono::steady_clock::now() + std::chrono::seconds(request.delay);
    pendingShot_ = std::move(pending);
}

void App::startRecording(const CaptureOverlay::Request& request, const std::string& output) {
    if (!recorder_) return;
    // The area is in the monitor's pixels; the recorder wants the desktop's.
    std::optional<Rect> area;
    const bool whole = request.area.width >= request.surfaceWidth - 1 && request.area.height >= request.surfaceHeight - 1;
    if (!whole) {
        Rect rect = request.area;
        if (wm_)
            for (const WindowManager::Screen& screen : wm_->screens())
                if (screen.name == output) {
                    rect.x += static_cast<float>(screen.x);
                    rect.y += static_cast<float>(screen.y);
                }
        area = rect;
    }
    const std::string program = Recorder::choose(Settings::get().captureRecorder());
    const std::string problem = recorder_->start(program, output, area, request.audioDesktop, request.audioMic);
    if (!problem.empty()) {
        showOsd({OsdEvent::Kind::Card, "\U000F044A", "Cannot record", problem, 0, false, false});
        return;
    }
    redrawAll();
}

void App::tickRecorder() {
    if (!recorder_) return;
    if (recorder_->tick()) {
        redrawAll();
        if (capture_) capture_->requestRedraw();
    }
    if (const std::optional<Recorder::Ended> ended = recorder_->takeEnded()) {
        redrawAll();
        if (ended->ok) {
            const std::string name = ended->path.substr(ended->path.find_last_of('/') + 1);
            showOsd({OsdEvent::Kind::Card, "\U000F0381", "Recording saved",
                     Recorder::format(ended->seconds) + "  ·  " + name, 0, false, true});
        } else {
            showOsd({OsdEvent::Kind::Card, "\U000F044A", "Recording failed", ended->log.empty() ? "No file was written" : ended->log, 0,
                     false, false});
        }
    }
}

void App::finishLiveShot(bool ok) {
    const PendingShot pending = *pendingShot_;
    std::unique_ptr<OutputCapture> done = std::move(liveShot_);
    pendingShot_.reset();
    if (!ok || !done || !done->finished() || !done->frame().data) {
        showOsd({OsdEvent::Kind::Card, "\U000F0100", "Could not capture the screen", "", 0, false, false});
        return;
    }
    const OutputCapture::Frame& frame = done->frame();
    std::shared_ptr<Image> picture = capture::toImage(frame.data, frame.width, frame.height, frame.stride, frame.format,
                                                      frame.flipped, 16384, newImageId(), 1);
    if (!picture || pending.request.surfaceWidth <= 0) {
        showOsd({OsdEvent::Kind::Card, "\U000F0100", "Could not capture the screen", "", 0, false, false});
        return;
    }
    deliverShot(*picture, pending.request);
}

void App::tickCapture() {
    tickRecorder();
    tickScroll();
    tickOcr();
    const auto now = std::chrono::steady_clock::now();
    const auto handleOf = [&](const std::string& name) -> wl_output* {
        for (auto& output : outputs_)
            if (output->name == name) return output->handle;
        return nullptr;
    };
    if (freezeWaiting_ && now >= freezeAt_) {
        freezeWaiting_ = false;
        if (wl_output* handle = handleOf(freezeOutput_)) {
            freeze_ = std::make_unique<OutputCapture>(shm_, shmFormats_, screencopy_, handle);
            freezeDeadline_ = now + std::chrono::milliseconds(1500);
        }
    }
    if (freeze_ && (freeze_->finished() || now >= freezeDeadline_)) finishCaptureFreeze();
    if (capture_) {
        capture_->tick();
        if (std::optional<CaptureOverlay::Request> request = capture_->takeRequest()) {
            carryOutShot(*request, capture_->frozen());
        }
        if (capture_->finished()) capture_.reset();
    }
    if (pendingShot_) {
        PendingShot& pending = *pendingShot_;
        if (!pending.started) {
            const int left = static_cast<int>(std::ceil(std::chrono::duration<double>(pending.at - now).count()));
            if (left > 0 && left != pending.shownSecond) {
                pending.shownSecond = left;
                showOsd({OsdEvent::Kind::Card, "\U000F13AB", (pending.request.record ? "Recording in " : "Capturing in ") + std::to_string(left), "", 0, false, true});
            }
            if (now >= pending.at) {
                pending.started = true;
                osd_.reset();  // gone before the picture is taken
                pending.liveAt = now + std::chrono::milliseconds(250);
            }
        } else if (pending.request.record) {
            if (now >= pending.liveAt) {
                const CaptureOverlay::Request request = pending.request;
                const std::string output = pending.output;
                pendingShot_.reset();
                startRecording(request, output);
            }
        } else if (!liveShot_ && now >= pending.liveAt) {
            if (wl_output* handle = handleOf(pending.output)) {
                liveShot_ = std::make_unique<OutputCapture>(shm_, shmFormats_, screencopy_, handle);
                pending.deadline = now + std::chrono::milliseconds(2000);
            } else {
                finishLiveShot(false);
            }
        } else if (liveShot_ && (liveShot_->finished() || now >= pending.deadline)) {
            finishLiveShot(liveShot_->finished());
        }
    }
}

int App::captureWait() const {
    const auto now = std::chrono::steady_clock::now();
    int wait = -1;
    const auto soon = [&](std::chrono::steady_clock::time_point at) {
        const int ms = std::max(0, static_cast<int>(std::chrono::ceil<std::chrono::milliseconds>(at - now).count()));
        wait = wait < 0 ? ms : std::min(wait, ms);
    };
    if (freezeWaiting_) soon(freezeAt_);
    if (pickWaiting_ || pickBlank_ || !pickFrames_.empty()) soon(pickAt_);
    if (pickerDone_) soon(now);
    if (freeze_) soon(freezeDeadline_);
    if (capture_) {
        const int own = capture_->timeout();
        if (own >= 0) wait = wait < 0 ? own : std::min(wait, own);
    }
    if (!ocrOut_.empty()) soon(ocrNext_);
    if (scroll_) wait = wait < 0 ? scroll_->timeout() : std::min(wait, scroll_->timeout());
    if (scrollSaved_.valid()) soon(now + std::chrono::milliseconds(50));
    if (recorder_) {
        const int own = recorder_->timeout();
        if (own >= 0) wait = wait < 0 ? own : std::min(wait, own);
    }
    if (pendingShot_) {
        const PendingShot& pending = *pendingShot_;
        if (!pending.started) soon(now + std::chrono::milliseconds(100));
        else if (!liveShot_) soon(pending.liveAt);
        else soon(pending.deadline);
    }
    return wait;
}

bool App::captureWindows() {
    if (!windowCapture_ && windowExports_ && shm_) {
        windowCapture_ = std::make_unique<WindowCapture>(shm_, shmFormats_, windowExports_);
        windowCapture_->useDmaBuf(dmabuf_.get());
    }
    return windowCapture_ != nullptr;
}

void App::beginShare(share::Request request) {
    // Behind the lock screen nobody is there to answer.
    if (lock_ || outputs_.empty()) {
        shareServer_->answer("");
        return;
    }
    const auto now = std::chrono::steady_clock::now();
    bool popups = panel_ || launcher_ || switcher_ || overview_ || song_ || capture_;
    for (const auto& output : outputs_)
        if (output->bar && output->bar->popupOpen()) popups = true;
    overview_.reset();
    backdropCapture_.reset();
    capture_.reset();
    clearForFullScreen();
    shareRequest_ = std::move(request);
    shareWaiting_ = true;
    shareAt_ = now + std::chrono::milliseconds(popups ? 320 : 0);
}

void App::endShare() {
    if (shareServer_) shareServer_->answer("");
    shareAreas_.clear();
    share_.reset();
    shareFrames_.clear();
    shareRequest_.reset();
    shareWaiting_ = false;
    shareAnswer_.clear();
}

int App::shareWait() const {
    if (!shareRequest_ && !share_) return -1;
    if (share_) return shareServer_->waiting() ? share_->timeout() : 0;
    return std::max(0, static_cast<int>(std::chrono::ceil<std::chrono::milliseconds>(shareAt_ - std::chrono::steady_clock::now()).count()));
}

void App::tickShare() {
    const auto now = std::chrono::steady_clock::now();
    if (!shareRequest_ && !share_) return;
    // Nobody waits for the answer any more: the app has stopped asking. Or the screen got locked.
    if (!shareServer_->waiting() || lock_) {
        endShare();
        return;
    }
    if (shareWaiting_ && now >= shareAt_) {
        shareWaiting_ = false;
        if (screencopy_ && shm_)
            for (const auto& output : outputs_)
                shareFrames_.emplace_back(output->name, std::make_unique<OutputCapture>(shm_, shmFormats_, screencopy_, output->handle));
        shareAt_ = now + std::chrono::milliseconds(700);
    }
    if (shareRequest_ && !shareWaiting_ &&
        (now >= shareAt_ || std::ranges::all_of(shareFrames_, [](const auto& frame) { return frame.second->finished(); }))) {
        std::map<std::string, std::shared_ptr<const Image>> screens;
        for (const auto& [name, frame] : shareFrames_) {
            if (!frame->finished() || !frame->frame().data) continue;
            const OutputCapture::Frame& f = frame->frame();
            screens[name] = capture::toImage(f.data, f.width, f.height, f.stride, f.format, f.flipped, 1000, newImageId(), 1);
        }
        shareFrames_.clear();
        Output* chosen = focusedOutput();
        share::Request request = std::move(*shareRequest_);
        shareRequest_.reset();
        if (!chosen) {
            endShare();
            return;
        }
        share_ = std::make_unique<SharePicker>(*this, chosen->handle, chosen->name, std::move(request), std::move(screens));
    }
    if (!share_) return;
    share_->tick();
    if (share_->takeWantsArea()) {
        share_->hide(true);
        for (const auto& output : outputs_) shareAreas_.push_back(std::make_unique<ShareArea>(*this, output->handle, output->name));
    }
    bool back = false;
    if (std::ranges::any_of(shareAreas_, [](const auto& area) { return area->drawing(); }))
        for (const auto& area : shareAreas_)
            if (!area->drawing()) area->clear();
    for (const auto& area : shareAreas_) {
        if (const auto drawn = area->takeResult()) {
            share_->area(area->outputName(), drawn->x, drawn->y, drawn->width, drawn->height);
            shareAreas_.clear();
            break;
        }
        back |= area->takeCancelled();
    }
    if (back) {
        shareAreas_.clear();
        share_->hide(false);
    }
    if (const auto answer = share_->takeAnswer()) shareAnswer_ = *answer;
    // The app hears it when the dialog is gone, so that it is not in the first picture shared.
    if (share_->finished()) {
        shareServer_->answer(shareAnswer_);
        shareAnswer_.clear();
        share_.reset();
        redrawAll();
    }
}
