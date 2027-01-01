// The lock screen, password prompts, and what happens when nobody is there.
#include "../app.hpp"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <utility>

void App::watchSecurity() {
    loop_.before([this] {
        if (logind_ && logind_->process()) lock();
        if (idle_) {
            if (logind_ && logind_->takeWoke()) idle_->woke();
            idle_->update();
        }
        syncPrompt(polkit_ && polkit_->process());
    });
    loop_.service(logind_);
    loop_.service(idle_);
    loop_.service(polkit_);
    loop_.watch([this] { return Loop::Watch{polkit_ ? polkit_->helperFd() : -1}; },
                [this] {
                    if (polkit_ && polkit_->readHelper()) syncPrompt(true);
                });
    loop_.watch([this] { return Loop::Watch{lock_ ? lock_->authFd() : -1}; },
                [this] {
                    if (lock_) lock_->collectAuth();
                });
    loop_.service<Backdrops>(backdrops_, [this](Backdrops& backdrops) {
        if (backdrops.collect() && lock_) lock_->backdropsChanged();
    });
    loop_.after([this] {
        if (std::exchange(lockPending_, false)) lock();
        if (lock_ && lock_->done()) {
            const bool wasLocked = lock_->locked();
            lock_.reset();
            if (logind_ && wasLocked) logind_->setLocked(false);
            flushDisplay();
            redrawSoon();
        }
        if (prompt_ && prompt_->finished()) prompt_.reset();
    });
}

void App::lock() {
    if (lock_) {
        // Already locked; a sleep that was waiting for the lock may go ahead.
        if (lock_->locked() && logind_) logind_->setLocked(true);
        return;
    }
    if (!sessionLocks_) {
        std::fprintf(stderr, "cannot lock: the compositor does not support ext-session-lock-v1\n");
        return;
    }
    // Nothing of the shell stays open above the lock.
    dismissBars();
    panel_.reset();
    switcher_.reset();
    overview_.reset();
    capture_.reset();
    scroll_.reset();
    freeze_.reset();
    freezeWaiting_ = false;
    pendingShot_.reset();
    liveShot_.reset();
    backdropCapture_.reset();
    launcher_.reset();
    if (notifications_) notifications_->hideAllToasts();
    toasts_.reset();
    song_.reset();
    menu_.reset();
    deskState_.renaming.clear();
    typing_.reset();
    prompt_.reset();  // a question that waits is asked again after unlocking
    pickers_.clear();
    pickFrames_.clear();
    pickWaiting_ = pickBlank_ = false;
    try {
        lock_ = std::make_unique<Lock>(*this);
    } catch (const std::exception& error) {
        std::fprintf(stderr, "cannot lock: %s\n", error.what());
        lock_.reset();
    }
    redrawAll();
}

void App::lockReached() {
    if (logind_) logind_->setLocked(true);
}

// Password prompts wait while the screen is locked: nobody could answer them there.
void App::syncPrompt(bool changed) {
    const bool wanted = polkit_ && polkit_->current() && !lock_;
    if (!wanted) {
        if (prompt_) prompt_->close();
        return;
    }
    if (prompt_) {
        if (!prompt_->isOpen()) prompt_->reopen();
        else if (changed) prompt_->changed();
        return;
    }
    Output* chosen = focusedOutput();
    if (!chosen) return;
    // It takes the keyboard, so nothing else of the shell that wants it stays open.
    clearForFullScreen();
    if (overview_) overview_->close();
    capture_.reset();
    pickers_.clear();
    pickFrames_.clear();
    pickWaiting_ = pickBlank_ = false;
    prompt_ = std::make_unique<Prompt>(*this, chosen->handle, chosen->name);
}
