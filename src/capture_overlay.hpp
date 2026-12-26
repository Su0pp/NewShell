#pragma once

#include <EGL/egl.h>

#include <chrono>
#include <cstdint>
#include <memory>
#include <optional>
#include <utility>
#include <string>
#include <vector>

#include "keys.hpp"
#include "protocols.hpp"
#include "scene.hpp"
#include "spring.hpp"
#include "target.hpp"
#include "ui.hpp"

class App;

// Saving and finding screenshots.
namespace shot {

struct Saved {
    std::string path;   // the file, when it was kept
    bool saved = false;
    bool copied = false;
    std::string error;  // empty when it worked
};

// The folder screenshots go to ($NEWSHELL_SHOTS, else ~/Pictures/Screenshots).
std::string folder();
// Cuts the area (pixels of `image`) out and writes it as a PNG and/or puts it on the clipboard.
// `marks` (surface pixels, times `markScale` to reach pixels of `image`) are drawn on the cut.
Saved write(const Image& image, int x, int y, int width, int height, bool copy, bool save,
            const std::vector<CaptureMark>& marks = {}, float markScale = 1);

// Reading the text in an area, with tesseract: starts it, and it is finished when ocrPoll says so.
// The text goes to the clipboard. `out` names the files it works with.
struct OcrStart {
    std::string out;    // empty when it could not start
    std::string error;
};
OcrStart ocrStart(const Image& image, int x, int y, int width, int height, const std::vector<CaptureMark>& marks = {},
                  float markScale = 1);
struct OcrResult {
    bool done = false;
    std::string text;   // what was read
    std::string error;  // why there is none, when it is something other than "no text there"
};
OcrResult ocrPoll(const std::string& out);

// The blur and pixelate brushes. A stroke takes the picture under it from a blurred or a pixelated
// copy of the whole picture, made the first time that brush is used, so the edges of a stroke are
// the same in the overlay and in the saved file, wherever the area is cut.
class Brushes {
public:
    // `pixels`: the untouched picture (4 bytes a pixel), kept by reference. `scale`: its pixels per
    // surface pixel.
    Brushes(const std::vector<unsigned char>& pixels, int width, int height, float scale);
    // Paints the stretch of a stroke from a to b (surface pixels), `width` wide, into `into`, a
    // picture the same size as the untouched one.
    void paint(int tool, std::pair<float, float> a, std::pair<float, float> b, float width, std::vector<unsigned char>& into);
    // Paints every brush stroke among `marks` into `into`, in order.
    void paintAll(const std::vector<CaptureMark>& marks, std::vector<unsigned char>& into);
    // Paints the newest stretch of a stroke (its last point, from the one before).
    void paintEnd(const CaptureMark& mark, std::vector<unsigned char>& into);

private:
    const std::vector<unsigned char>& source(int tool);
    const std::vector<unsigned char>& pixels_;
    int width_, height_;
    float scale_;
    std::vector<unsigned char> blurred_, pixelated_;
};
bool anyBrush(const std::vector<CaptureMark>& marks);

struct Recent {
    std::string path, name;
    bool video = false;
};
// The newest captures in the folder, newest first.
std::vector<Recent> recent(std::size_t count);

}  // namespace shot

// A window the capture overlay can pick, in the monitor's own coordinates (logical pixels).
struct CaptureWindow {
    std::string title;
    Rect rect;
};

// The capture overlay: the frozen screen, dimmed, where you pick what to capture (an area, a
// window or the whole screen) and what happens to it. A screenshot is cut from the frozen picture,
// so it is what was on screen when the overlay was asked for.
class CaptureOverlay : public PointerTarget {
public:
    // What was chosen, for the app to carry out once the overlay is gone.
    struct Request {
        Rect area;                           // surface pixels
        float surfaceWidth = 0, surfaceHeight = 0;
        bool copy = true, save = true;
        int delay = 0;                       // seconds to wait, then take a new picture
        bool record = false;                 // a video of the area, not a picture
        bool audioDesktop = true, audioMic = false;
        std::vector<CaptureMark> marks;      // drawn on the picture (surface pixels)
        bool scroll = false;                 // go on with a capture of the whole page
        bool ocr = false;                    // read the text in the area instead of keeping a picture
    };

    CaptureOverlay(App& app, wl_output* output, std::string outputName, std::shared_ptr<const Image> frozen,
                   std::vector<CaptureWindow> windows, bool record = false);
    ~CaptureOverlay() override;
    CaptureOverlay(const CaptureOverlay&) = delete;
    CaptureOverlay& operator=(const CaptureOverlay&) = delete;

    wl_surface* surface() const { return surface_; }
    const std::string& outputName() const { return outputName_; }
    const std::shared_ptr<const Image>& frozen() const { return frozen_; }

    void requestRedraw();
    // Fades away. Whoever owns the overlay deletes it once finished() is true.
    void close();
    // Escape: the list of recent captures first, then the overlay.
    void dismiss();
    void typed(const KeyPress& press);
    bool isOpen() const { return open_; }
    bool finished() const { return !open_ && present_.value() <= 0.002f && drawn_; }
    // Set once when the choice was made.
    std::optional<Request> takeRequest();
    // Thumbnails of the recent captures have arrived.
    void picturesChanged();

    // Milliseconds until something time-based is due, or -1.
    int timeout() const;
    void tick();

    bool pointerMoved(float x, float y) override;
    void pointerButton(bool pressed) override;
    void pointerSecondary() override {}
    void pointerMiddle() override {}
    void pointerScrolled(int) override {}
    void pointerLeft() override;
    bool overClickable() const override { return isClickable(ui_.hovered()); }

private:
    using Clock = std::chrono::steady_clock;
    enum class Mode { Region, Window, Screen };
    enum class Drag { None, Create, Move, Resize };
    struct Point {
        float x, y;
    };
    static constexpr int edgeLeft = 1, edgeRight = 2, edgeTop = 4, edgeBottom = 8;

    void setMode(Mode mode);
    void cycleDelay();
    void toggleCopy();
    void toggleSave();
    void toggleKind();
    void toggleMark();
    void undoMark();
    void redoMark();
    void markPoint(const Point& at);
    void chooseTool(int tool);
    void chooseSize(int size);
    bool canBrush() const;
    // Makes `shown_` again from the frozen picture and the brush strokes.
    void repaintBrushes();
    void finishMark();
    void go(bool ocr = false, bool scroll = false);
    void say(const std::string& note);
    void openRecents();
    void activate(const Control& clicked);
    void recentAction(const Control& clicked);
    // Which edges of the selection the point is on (a mask), 0 when none.
    int edgesAt(const Point& at) const;
    int windowAt(const Point& at) const;
    Rect area() const;
    bool hasArea() const;
    bool stops() const;  // the button ends the recording that is running
    Rect clamped(Rect rect) const;

    void draw();
    void advanceAnimations();
    CaptureState gather();
    void setScale(std::uint32_t scale120);

    static void onConfigure(void* data, zwlr_layer_surface_v1* layerSurface, std::uint32_t serial,
                            std::uint32_t width, std::uint32_t height);
    static void onClosed(void* data, zwlr_layer_surface_v1* layerSurface);
    static void onPreferredBufferScale(void* data, wl_surface* surface, std::int32_t factor);
    static void onFractionalScale(void* data, wp_fractional_scale_v1* object, std::uint32_t scale120);
    static void onFrame(void* data, wl_callback* callback, std::uint32_t time);

    App& app_;
    std::string outputName_;
    std::shared_ptr<const Image> frozen_;
    std::vector<CaptureWindow> windows_;

    wl_surface* surface_ = nullptr;
    zwlr_layer_surface_v1* layerSurface_ = nullptr;
    wp_viewport* viewport_ = nullptr;
    wp_fractional_scale_v1* fractionalScale_ = nullptr;
    wl_callback* frame_ = nullptr;
    wl_egl_window* window_ = nullptr;
    EGLSurface eglSurface_ = EGL_NO_SURFACE;

    int width_ = 0;
    int height_ = 0;
    std::uint32_t scale120_ = 120;
    bool dirty_ = false;
    bool animating_ = false;
    bool drawn_ = false;
    bool open_ = true;
    Clock::time_point lastFrame_;

    Interaction ui_;
    Scene scene_;
    std::optional<Point> pointer_;
    Spring present_{theme::springEffects};

    Mode mode_ = Mode::Region;
    Rect selection_{};  // the area picked in region mode
    bool hasSelection_ = false;
    int hovered_ = -1;  // the window under the pointer
    int picked_ = -1;   // the window clicked
    Clock::time_point lastClick_{};
    int lastClickWindow_ = -2;
    Drag drag_ = Drag::None;
    int dragEdges_ = 0;
    Point dragFrom_{0, 0};
    Rect dragStart_{};
    bool pressedOnPicture_ = false;

    int delay_ = 0;
    bool copy_ = true;
    bool save_ = true;
    bool record_ = false;
    bool audioDesktop_ = true, audioMic_ = false;
    bool markUp_ = false;
    int markTool_ = 0, markColor_ = 0;
    int markSizes_[captureMarkTools] = {1, 1, 1, 1, 1, 1};  // each tool keeps its own width
    std::vector<CaptureMark> marks_;
    std::vector<CaptureMark> undone_;  // what undo took off, for redo
    // The frozen picture with the blur and pixelate strokes on it, shown instead of it while there
    // are any.
    std::shared_ptr<Image> shown_;
    std::unique_ptr<shot::Brushes> brushes_;
    bool drawing_ = false;
    bool recentsOpen_ = false;
    std::vector<shot::Recent> recents_;
    std::string note_;
    Clock::time_point noteUntil_{};
    std::optional<Request> request_;
};
