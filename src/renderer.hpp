#pragma once

#include <GLES3/gl3.h>

#include <cstdint>
#include <map>
#include <string>
#include <unordered_map>
#include <tuple>
#include <vector>

#include "image.hpp"
#include "text.hpp"
#include "theme.hpp"

// A rectangle in logical pixels, origin at the top left of the surface.
struct Rect {
    float x, y, width, height;
};

// One corner radius each, so connected shapes can have tighter inner corners.
struct Radii {
    float topLeft, topRight, bottomRight, bottomLeft;

    constexpr Radii(float all) : Radii(all, all, all, all) {}
    constexpr Radii(float tl, float tr, float br, float bl)
        : topLeft(tl), topRight(tr), bottomRight(br), bottomLeft(bl) {}
};

// Draws antialiased rounded rectangles, pictures and text. Needs a current OpenGL ES context when
// constructed and used; its GL objects are freed along with that context.
class Renderer {
public:
    Renderer();
    Renderer(const Renderer&) = delete;
    Renderer& operator=(const Renderer&) = delete;

    // Clears to transparent and sets up the logical to real pixel mapping.
    void begin(int logicalWidth, int logicalHeight, int bufferWidth, int bufferHeight);
    void roundedRect(const Rect& rect, const Radii& radii, const theme::Color& color);
    // Sends what is still waiting. Before the buffers are swapped.
    void flush();
    // Everything drawn after this shows only inside the rectangle (logical pixels), until
    // unclip(): for a list that scrolls.
    void clip(const Rect& area);
    void unclip();
    // Draws a wavy line from (x, y) to the right, width long, y being its middle. The wave moves
    // smoothly by any fraction of a pixel.
    void wave(float x, float y, float width, float amplitude, float wavelength, float phase, float thickness,
              const theme::Color& color);
    // Draws a square picture stretched to the rectangle, with rounded corners.
    // With fill the picture covers the box without being stretched: the middle of it is shown.
    void picture(const Rect& rect, float radius, const Image& image, float opacity = 1.0f, bool fill = false);
    // Draws one line of text or an icon, centred in the box. With alignLeft the
    // text starts at the box's left edge instead of being centred across it.
    void text(const Rect& box, const std::string& content, const TextStyle& style,
              float opacity = 1.0f, bool alignLeft = false);

    // How wide a line of text is in logical pixels, without drawing it.
    float textWidth(const std::string& content, const TextStyle& style) const;
    // The lines the text wraps to in a box this wide (logical pixels).
    int textLines(const std::string& content, const TextStyle& style, float width) const {
        return rasterizer_.lineCount(content, style, static_cast<int>(width));
    }

private:
    // Text, font, size, weight, icon, colour, scale and maximum width.
    using TextKey = std::tuple<std::string, std::string, int, int, bool, std::uint32_t, float, int, int,
                          std::size_t, std::uint32_t, bool>;
    struct CachedText {
        GLuint texture;
        int width, height;
        float anchorX, anchorY, startX;
        std::uint64_t lastUse;
    };
    struct CachedPicture {
        GLuint texture;
        std::uint64_t lastUse;
        std::uint64_t version = 0;
        int width = 0, height = 0;
        bool dma = false;  // an imported GPU buffer: no mipmaps, no uploads
    };

    // The rectangle in real pixels, edges snapped so straight sides stay sharp.
    Rect snapped(const Rect& rect) const;
    GLuint pictureTexture(const Image& image);
    GLuint importBuffer(const DmaBuffer& buffer);
    void forgetDeadBuffers();

public:
    // Lets the textures of pictures go but the `keep` most recently drawn (they are made again from their pixels if
    // drawn again). Needs a current context. Window pictures (GPU buffers) are left alone.
    void trimPictures(std::size_t keep);

private:
    const CachedText& cachedText(const std::string& content, const TextStyle& style, int maxWidth);

    GLuint program_ = 0;
    GLint viewportLocation_ = -1;
    struct ShapeData {
        float rect[4], radii[4], color[4];
    };
    GLuint shapeArray_ = 0, shapeBuffer_ = 0;
    std::vector<ShapeData> shapes_;  // not sent yet

    int bufferHeight_ = 0;

    GLuint waveProgram_ = 0;
    GLint waveViewportLocation_ = -1;
    GLint waveRectLocation_ = -1;
    GLint waveSpanLocation_ = -1;
    GLint waveShapeLocation_ = -1;
    GLint waveColorLocation_ = -1;

    GLuint textProgram_ = 0;
    GLint textViewportLocation_ = -1;
    GLint textRectLocation_ = -1;
    GLint textOpacityLocation_ = -1;

    GLuint pictureProgram_ = 0;
    GLint pictureViewportLocation_ = -1;
    GLint pictureRectLocation_ = -1;
    GLint pictureRadiusLocation_ = -1;
    GLint pictureOpacityLocation_ = -1;
    GLint pictureCropLocation_ = -1;

    TextRasterizer rasterizer_;
    std::map<TextKey, CachedText> textCache_;
    mutable std::unordered_map<std::string, float> widthCache_;  // see textWidth()
    std::map<std::uint64_t, CachedPicture> pictureCache_;  // by image id
    std::uint64_t useCounter_ = 0;
    std::uint64_t deadSeen_ = 0;  // how far through the destroyed GPU buffers this has got

    float scaleX_ = 1.0f;
    float scaleY_ = 1.0f;
};
