#pragma once

#include <chrono>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "capture.hpp"
#include "keys.hpp"
#include "layer.hpp"
#include "stitch.hpp"

// A screenshot of something longer than the screen. The rest of the monitor is dimmed around the chosen area, which is
// left open: what is under it is scrolled as always, by hand or by a virtual pointer, and every picture of it is added
// to a tall one.
class ScrollCapture : public LayerWindow {
public:
    struct Request {
        Rect area;                                   // in the monitor's logical pixels
        float surfaceWidth = 0, surfaceHeight = 0;   // the monitor's size in them
        bool copy = true, save = true;
    };
    using Grab = std::function<std::unique_ptr<OutputCapture>()>;

    // `frozen` is what the monitor looked like when the area was chosen: the first picture. `grab` takes the ones that
    // follow. `pointers` may be null, and then it cannot scroll by itself.
    ScrollCapture(App& app, wl_output* output, std::string outputName, const Request& request, const Image& frozen, Grab grab,
                  zwlr_virtual_pointer_manager_v1* pointers);
    ~ScrollCapture() override;

    const std::string& outputName() const { return outputName_; }
    const Request& request() const { return request_; }
    void typed(const KeyPress& press);
    // Takes the last picture and is done soon after.
    void finish();
    void cancel() { cancelled_ = true; }
    bool cancelled() const { return cancelled_; }
    bool done() const { return done_; }
    // The tall picture, once it is done.
    std::shared_ptr<Image> take();

    // Milliseconds until something is due.
    int timeout() const;
    void tick();

    void pointerButton(bool pressed) override;

protected:
    bool advance(float seconds) override;
    Scene layout(Renderer& renderer) override;
    void drawn() override;

private:
    using Clock = std::chrono::steady_clock;

    // Where the bar with the buttons goes: beside the area, or over its end when there is no room.
    Rect barRect() const;
    bool barInside() const;
    void look();                          // a picture has arrived
    void say(std::string words, bool bad = false);
    void setAuto(bool on);
    void autoStep(Stitcher::Step step);   // decides when to turn the wheel again
    void turn(int notches);

    std::string outputName_;
    Request request_;
    Grab grab_;
    zwlr_virtual_pointer_manager_v1* pointers_;
    wl_output* output_;
    zwlr_virtual_pointer_v1* wheel_ = nullptr;

    int x_ = 0, y_ = 0, cutWidth_ = 0, cutHeight_ = 0;  // the area in the picture's pixels
    int strip_ = 0;                                     // how much of its end the bar covers
    int frameWidth_ = 0;
    float scale_ = 1;
    Stitcher stitcher_;
    std::vector<unsigned char> pixels_;                 // the picture being added
    std::unique_ptr<OutputCapture> frame_;
    Clock::time_point frameDeadline_{}, nextFrame_{};
    int failures_ = 0, still_ = 0;

    std::string words_;
    bool bad_ = false;
    bool hidden_ = false;      // the bar is taken away for the last picture
    bool ending_ = false, done_ = false, cancelled_ = false;

    bool auto_ = false;
    bool everMoved_ = false;   // the wheel has moved something
    bool upwards_ = false;     // it began at the end of the page
    int direction_ = 1;        // -1 where the wheel is the other way round
    int notches_ = 1, turned_ = 0, misses_ = 0, retreats_ = 0;
    int stepStart_ = 0;
    Clock::time_point stepAt_{}, armedAt_{};
};
