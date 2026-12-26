#include "renderer.hpp"

#include <EGL/egl.h>
#include <EGL/eglext.h>
#include <GLES2/gl2ext.h>

#include "dmabuf.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <format>
#include <stdexcept>
#include <string>

namespace {

// One quad per shape, built from gl_VertexID, so no vertex buffers are needed.
// It is one pixel larger than the shape to leave room for antialiasing.
constexpr const char* shapeVertexSource = R"(#version 300 es
precision highp float;
uniform vec2 uViewport;
layout(location = 0) in vec4 aRect;  // x, y, width, height in real pixels
layout(location = 1) in vec4 aRadii;  // top left, top right, bottom right, bottom left
layout(location = 2) in vec4 aColor;  // premultiplied
out vec2 vPosition;
flat out vec4 vRect;
flat out vec4 vRadii;
flat out vec4 vColor;
void main() {
    vec2 corner = vec2(gl_VertexID & 1, gl_VertexID >> 1);
    vPosition = aRect.xy - 1.0 + corner * (aRect.zw + 2.0);
    vRect = aRect;
    vRadii = aRadii;
    vColor = aColor;
    vec2 clip = vPosition / uViewport * 2.0 - 1.0;
    gl_Position = vec4(clip.x, -clip.y, 0.0, 1.0);
}
)";

// The same for pictures and waves, which come one at a time.
constexpr const char* vertexSource = R"(#version 300 es
precision highp float;
uniform vec2 uViewport;
uniform vec4 uRect;  // x, y, width, height in real pixels
out vec2 vPosition;
void main() {
    vec2 corner = vec2(gl_VertexID & 1, gl_VertexID >> 1);
    vPosition = uRect.xy - 1.0 + corner * (uRect.zw + 2.0);
    vec2 clip = vPosition / uViewport * 2.0 - 1.0;
    gl_Position = vec4(clip.x, -clip.y, 0.0, 1.0);
}
)";

// Signed distance to a rounded box: negative inside, positive outside. Turning
// that distance into coverage gives smooth edges at any scale.
constexpr const char* fragmentSource = R"(#version 300 es
precision highp float;
flat in vec4 vRect;
flat in vec4 vRadii;
flat in vec4 vColor;
in vec2 vPosition;
out vec4 fragColor;
void main() {
    vec2 halfSize = vRect.zw * 0.5;
    vec2 p = vPosition - (vRect.xy + halfSize);
    float radius = p.x < 0.0 ? (p.y < 0.0 ? vRadii.x : vRadii.w)
                             : (p.y < 0.0 ? vRadii.y : vRadii.z);
    vec2 q = abs(p) - halfSize + radius;
    float distance = min(max(q.x, q.y), 0.0) + length(max(q, 0.0)) - radius;
    fragColor = vColor * clamp(0.5 - distance, 0.0, 1.0);
}
)";

// A line that waves: y = centre + amplitude * sin(k * x - phase), drawn with round ends and
// smooth edges at any position, so it can move by less than a pixel without stepping.
constexpr const char* waveFragmentSource = R"(#version 300 es
precision highp float;
uniform vec4 uSpan;   // start x, end x, centre y, half thickness (real pixels)
uniform vec4 uShape;  // amplitude, k (radians per pixel), phase, unused
uniform vec4 uColor;  // premultiplied
in vec2 vPosition;
out vec4 fragColor;
float curve(float x) { return uSpan.z + uShape.x * sin(uShape.y * x - uShape.z); }
void main() {
    float distance;
    if (vPosition.x < uSpan.x) {
        distance = length(vec2(vPosition.x - uSpan.x, vPosition.y - curve(uSpan.x)));
    } else if (vPosition.x > uSpan.y) {
        distance = length(vec2(vPosition.x - uSpan.y, vPosition.y - curve(uSpan.y)));
    } else {
        float slope = uShape.x * uShape.y * cos(uShape.y * vPosition.x - uShape.z);
        distance = abs(vPosition.y - curve(vPosition.x)) / sqrt(1.0 + slope * slope);
    }
    fragColor = uColor * clamp(0.5 - (distance - uSpan.w), 0.0, 1.0);
}
)";

// Text is already rasterized at the right size; this copies it pixel for pixel.
constexpr const char* textVertexSource = R"(#version 300 es
precision highp float;
uniform vec2 uViewport;
uniform vec4 uRect;  // x, y, width, height in real pixels
out vec2 vTexture;
void main() {
    vec2 corner = vec2(gl_VertexID & 1, gl_VertexID >> 1);
    vTexture = corner;
    vec2 clip = (uRect.xy + corner * uRect.zw) / uViewport * 2.0 - 1.0;
    gl_Position = vec4(clip.x, -clip.y, 0.0, 1.0);
}
)";

constexpr const char* textFragmentSource = R"(#version 300 es
precision highp float;
uniform sampler2D uTexture;
uniform float uOpacity;
in vec2 vTexture;
out vec4 fragColor;
void main() {
    // cairo stores BGRA, premultiplied, so opacity scales all four channels.
    fragColor = texture(uTexture, vTexture).bgra * uOpacity;
}
)";

// A picture cut to a rounded square, using the same distance field as the shapes.
constexpr const char* pictureFragmentSource = R"(#version 300 es
precision highp float;
uniform sampler2D uTexture;
uniform vec4 uRect;
uniform float uRadius;
uniform float uOpacity;
uniform vec4 uCrop;  // the part of the texture shown: x, y, width, height in 0..1
in vec2 vPosition;
out vec4 fragColor;
void main() {
    vec2 halfSize = uRect.zw * 0.5;
    vec2 p = vPosition - (uRect.xy + halfSize);
    vec2 q = abs(p) - halfSize + uRadius;
    float distance = min(max(q.x, q.y), 0.0) + length(max(q, 0.0)) - uRadius;
    // The negative bias keeps the picture crisp where mipmaps would blend two sizes.
    vec2 at = uCrop.xy + (vPosition - uRect.xy) / uRect.zw * uCrop.zw;
    vec4 color = texture(uTexture, at, -0.6);  // premultiplied
    fragColor = color * (uOpacity * clamp(0.5 - distance, 0.0, 1.0));
}
)";

// Enough for every label on several monitors; the oldest are dropped beyond it.
constexpr std::size_t textCacheLimit = 192;
constexpr std::size_t pictureCacheLimit = 128;  // the wallpaper carousel shows several, the overview a window each

GLuint compile(GLenum type, const char* source) {
    const GLuint shader = glCreateShader(type);
    glShaderSource(shader, 1, &source, nullptr);
    glCompileShader(shader);
    GLint ok = GL_FALSE;
    glGetShaderiv(shader, GL_COMPILE_STATUS, &ok);
    if (!ok) {
        char log[1024] = {};
        glGetShaderInfoLog(shader, sizeof log, nullptr, log);
        glDeleteShader(shader);
        throw std::runtime_error(std::format("shader compile failed: {}", log));
    }
    return shader;
}

}  // namespace

namespace {

GLuint linkProgram(const char* vertexCode, const char* fragmentCode) {
    const GLuint vertex = compile(GL_VERTEX_SHADER, vertexCode);
    const GLuint fragment = compile(GL_FRAGMENT_SHADER, fragmentCode);
    const GLuint program = glCreateProgram();
    glAttachShader(program, vertex);
    glAttachShader(program, fragment);
    glLinkProgram(program);
    glDeleteShader(vertex);
    glDeleteShader(fragment);

    GLint ok = GL_FALSE;
    glGetProgramiv(program, GL_LINK_STATUS, &ok);
    if (!ok) {
        char log[1024] = {};
        glGetProgramInfoLog(program, sizeof log, nullptr, log);
        throw std::runtime_error(std::format("shader link failed: {}", log));
    }
    return program;
}

}  // namespace

Renderer::Renderer() {
    program_ = linkProgram(shapeVertexSource, fragmentSource);
    viewportLocation_ = glGetUniformLocation(program_, "uViewport");
    glGenVertexArrays(1, &shapeArray_);
    glGenBuffers(1, &shapeBuffer_);
    glBindVertexArray(shapeArray_);
    glBindBuffer(GL_ARRAY_BUFFER, shapeBuffer_);
    for (GLuint i = 0; i < 3; ++i) {
        glEnableVertexAttribArray(i);
        glVertexAttribPointer(i, 4, GL_FLOAT, GL_FALSE, sizeof(ShapeData),
                              reinterpret_cast<const void*>(static_cast<std::uintptr_t>(i * 4 * sizeof(float))));
        glVertexAttribDivisor(i, 1);  // one set for each shape
    }
    glBindVertexArray(0);

    waveProgram_ = linkProgram(vertexSource, waveFragmentSource);
    waveViewportLocation_ = glGetUniformLocation(waveProgram_, "uViewport");
    waveRectLocation_ = glGetUniformLocation(waveProgram_, "uRect");
    waveSpanLocation_ = glGetUniformLocation(waveProgram_, "uSpan");
    waveShapeLocation_ = glGetUniformLocation(waveProgram_, "uShape");
    waveColorLocation_ = glGetUniformLocation(waveProgram_, "uColor");

    textProgram_ = linkProgram(textVertexSource, textFragmentSource);
    textViewportLocation_ = glGetUniformLocation(textProgram_, "uViewport");
    textRectLocation_ = glGetUniformLocation(textProgram_, "uRect");
    textOpacityLocation_ = glGetUniformLocation(textProgram_, "uOpacity");

    // Pictures share the shapes' vertex shader.
    pictureProgram_ = linkProgram(vertexSource, pictureFragmentSource);
    pictureViewportLocation_ = glGetUniformLocation(pictureProgram_, "uViewport");
    pictureRectLocation_ = glGetUniformLocation(pictureProgram_, "uRect");
    pictureRadiusLocation_ = glGetUniformLocation(pictureProgram_, "uRadius");
    pictureOpacityLocation_ = glGetUniformLocation(pictureProgram_, "uOpacity");
    pictureCropLocation_ = glGetUniformLocation(pictureProgram_, "uCrop");

    rasterizer_.checkFont(theme::fontText);
    rasterizer_.checkFont(theme::fontIcon);
}

void Renderer::begin(int logicalWidth, int logicalHeight, int bufferWidth, int bufferHeight) {
    forgetDeadBuffers();
    shapes_.clear();
    scaleX_ = static_cast<float>(bufferWidth) / logicalWidth;
    scaleY_ = static_cast<float>(bufferHeight) / logicalHeight;

    bufferHeight_ = bufferHeight;
    glDisable(GL_SCISSOR_TEST);
    glViewport(0, 0, bufferWidth, bufferHeight);
    glClearColor(0.0f, 0.0f, 0.0f, 0.0f);
    glClear(GL_COLOR_BUFFER_BIT);

    glEnable(GL_BLEND);
    glBlendFunc(GL_ONE, GL_ONE_MINUS_SRC_ALPHA);  // premultiplied alpha
    glUseProgram(textProgram_);
    glUniform2f(textViewportLocation_, static_cast<float>(bufferWidth),
                static_cast<float>(bufferHeight));
    glUseProgram(pictureProgram_);
    glUniform2f(pictureViewportLocation_, static_cast<float>(bufferWidth),
                static_cast<float>(bufferHeight));
    glUseProgram(waveProgram_);
    glUniform2f(waveViewportLocation_, static_cast<float>(bufferWidth),
                static_cast<float>(bufferHeight));
    glUseProgram(program_);
    glUniform2f(viewportLocation_, static_cast<float>(bufferWidth),
                static_cast<float>(bufferHeight));
}

Rect Renderer::snapped(const Rect& rect) const {
    const float left = std::round(rect.x * scaleX_);
    const float top = std::round(rect.y * scaleY_);
    return {left, top, std::round((rect.x + rect.width) * scaleX_) - left,
            std::round((rect.y + rect.height) * scaleY_) - top};
}

void Renderer::roundedRect(const Rect& rect, const Radii& radii, const theme::Color& color) {
    const auto [left, top, width, height] = snapped(rect);
    if (width <= 0.0f || height <= 0.0f || color.a <= 0.0f) return;

    // A radius can be at most half the shorter side (that is what "full" means).
    const float limit = std::min(width, height) * 0.5f;
    const float scale = std::min(scaleX_, scaleY_);
    const auto fit = [&](float radius) { return std::min(radius * scale, limit); };

    shapes_.push_back({{left, top, width, height},
                       {fit(radii.topLeft), fit(radii.topRight), fit(radii.bottomRight), fit(radii.bottomLeft)},
                       {color.r * color.a, color.g * color.a, color.b * color.a, color.a}});
}

// Shapes that follow each other go to the driver together: a call for each of the visualizer's bars, at every
// frame, was most of what the shell cost while music plays. Anything else that is drawn sends them first, so
// the order stays as it was asked for.
void Renderer::flush() {
    if (shapes_.empty()) return;
    glUseProgram(program_);
    glBindVertexArray(shapeArray_);
    glBindBuffer(GL_ARRAY_BUFFER, shapeBuffer_);
    glBufferData(GL_ARRAY_BUFFER, static_cast<GLsizeiptr>(shapes_.size() * sizeof(ShapeData)), shapes_.data(), GL_STREAM_DRAW);
    glDrawArraysInstanced(GL_TRIANGLE_STRIP, 0, 4, static_cast<GLsizei>(shapes_.size()));
    glBindVertexArray(0);
    shapes_.clear();
}

void Renderer::clip(const Rect& area) {
    flush();
    const Rect real = snapped(area);
    glEnable(GL_SCISSOR_TEST);
    // OpenGL counts rows from the bottom.
    glScissor(static_cast<GLint>(real.x), static_cast<GLint>(bufferHeight_ - real.y - real.height),
              std::max(0, static_cast<GLsizei>(real.width)), std::max(0, static_cast<GLsizei>(real.height)));
}

void Renderer::unclip() {
    flush();
    glDisable(GL_SCISSOR_TEST);
}

void Renderer::wave(float x, float y, float width, float amplitude, float wavelength, float phase,
                    float thickness, const theme::Color& color) {
    if (width <= 0.0f || color.a <= 0.0f) return;
    flush();
    const float sx = scaleX_, sy = scaleY_;
    const float half = thickness * 0.5f * sy, amp = amplitude * sy;
    const float left = x * sx - half, right = (x + width) * sx + half;
    glUseProgram(waveProgram_);
    glUniform4f(waveRectLocation_, left, y * sy - amp - half, right - left, 2.0f * (amp + half));
    glUniform4f(waveSpanLocation_, x * sx, (x + width) * sx, y * sy, half);
    glUniform4f(waveShapeLocation_, amp, 6.2831853f / (wavelength * sx), phase, 0.0f);
    glUniform4f(waveColorLocation_, color.r * color.a, color.g * color.a, color.b * color.a, color.a);
    glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
}

void Renderer::picture(const Rect& rect, float radius, const Image& image, float opacity, bool fill) {
    const Rect area = snapped(rect);
    if (area.width <= 0.0f || area.height <= 0.0f || opacity <= 0.0f || image.size <= 0) return;

    const GLuint texture = pictureTexture(image);
    if (texture == 0) return;  // a GPU buffer that could not be imported
    flush();
    glUseProgram(pictureProgram_);
    glBindTexture(GL_TEXTURE_2D, texture);
    glUniform4f(pictureRectLocation_, area.x, area.y, area.width, area.height);
    glUniform1f(pictureRadiusLocation_, std::min(radius * std::min(scaleX_, scaleY_),
                                                 std::min(area.width, area.height) * 0.5f));
    glUniform1f(pictureOpacityLocation_, opacity);
    // Filling shows the middle of the picture that covers the box, like a crop to fill; the
    // picture is not stretched.
    float cropX = 0, cropY = 0, cropWidth = 1, cropHeight = 1;
    if (fill) {
        const float imageHeight = static_cast<float>(image.height ? image.height : image.size);
        const float imageAspect = static_cast<float>(image.size) / imageHeight;
        const float boxAspect = area.width / area.height;
        if (boxAspect > imageAspect) {  // wider than the picture: a horizontal band of it
            cropHeight = imageAspect / boxAspect;
            cropY = (1 - cropHeight) / 2;
        } else {
            cropWidth = boxAspect / imageAspect;
            cropX = (1 - cropWidth) / 2;
        }
    }
    if (image.flipped) {  // rows run bottom to top: read the picture upside down
        cropY += cropHeight;
        cropHeight = -cropHeight;
    }
    glUniform4f(pictureCropLocation_, cropX, cropY, cropWidth, cropHeight);
    glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
}

void Renderer::trimPictures(std::size_t keep) {
    std::vector<std::pair<std::uint64_t, std::uint64_t>> ordered;  // lastUse, id
    for (const auto& [id, cached] : pictureCache_) {
        if (!cached.dma) ordered.emplace_back(cached.lastUse, id);
    }
    if (ordered.size() <= keep) return;
    std::ranges::sort(ordered);
    for (std::size_t i = 0; i + keep < ordered.size(); ++i) {
        const auto found = pictureCache_.find(ordered[i].second);
        glDeleteTextures(1, &found->second.texture);
        pictureCache_.erase(found);
    }
}

void Renderer::forgetDeadBuffers() {
    for (const std::uint64_t id : deadBuffersSince(deadSeen_)) {
        const auto found = pictureCache_.find(id);
        if (found == pictureCache_.end()) continue;
        glDeleteTextures(1, &found->second.texture);
        pictureCache_.erase(found);
    }
}

// Makes a texture that is the GPU buffer itself: the compositor drawing into the buffer again
// changes what the texture shows, with no copy.
GLuint Renderer::importBuffer(const DmaBuffer& buffer) {
    static const auto createImage =
        reinterpret_cast<PFNEGLCREATEIMAGEKHRPROC>(eglGetProcAddress("eglCreateImageKHR"));
    static const auto destroyImage =
        reinterpret_cast<PFNEGLDESTROYIMAGEKHRPROC>(eglGetProcAddress("eglDestroyImageKHR"));
    static const auto bindImage = reinterpret_cast<PFNGLEGLIMAGETARGETTEXTURE2DOESPROC>(
        eglGetProcAddress("glEGLImageTargetTexture2DOES"));
    if (!createImage || !destroyImage || !bindImage) return 0;
    const EGLDisplay display = eglGetCurrentDisplay();
    const char* listed = eglQueryString(display, EGL_EXTENSIONS);
    const bool modifiers = listed && std::strstr(listed, "EGL_EXT_image_dma_buf_import_modifiers");

    static constexpr EGLint fdAt[] = {EGL_DMA_BUF_PLANE0_FD_EXT, EGL_DMA_BUF_PLANE1_FD_EXT,
                                      EGL_DMA_BUF_PLANE2_FD_EXT, EGL_DMA_BUF_PLANE3_FD_EXT};
    static constexpr EGLint offsetAt[] = {EGL_DMA_BUF_PLANE0_OFFSET_EXT, EGL_DMA_BUF_PLANE1_OFFSET_EXT,
                                          EGL_DMA_BUF_PLANE2_OFFSET_EXT, EGL_DMA_BUF_PLANE3_OFFSET_EXT};
    static constexpr EGLint pitchAt[] = {EGL_DMA_BUF_PLANE0_PITCH_EXT, EGL_DMA_BUF_PLANE1_PITCH_EXT,
                                         EGL_DMA_BUF_PLANE2_PITCH_EXT, EGL_DMA_BUF_PLANE3_PITCH_EXT};
    static constexpr EGLint lowAt[] = {EGL_DMA_BUF_PLANE0_MODIFIER_LO_EXT, EGL_DMA_BUF_PLANE1_MODIFIER_LO_EXT,
                                       EGL_DMA_BUF_PLANE2_MODIFIER_LO_EXT, EGL_DMA_BUF_PLANE3_MODIFIER_LO_EXT};
    static constexpr EGLint highAt[] = {EGL_DMA_BUF_PLANE0_MODIFIER_HI_EXT, EGL_DMA_BUF_PLANE1_MODIFIER_HI_EXT,
                                        EGL_DMA_BUF_PLANE2_MODIFIER_HI_EXT, EGL_DMA_BUF_PLANE3_MODIFIER_HI_EXT};
    std::vector<EGLint> attributes = {EGL_WIDTH, buffer.width(), EGL_HEIGHT, buffer.height(),
                                      EGL_LINUX_DRM_FOURCC_EXT, static_cast<EGLint>(buffer.format())};
    for (int plane = 0; plane < buffer.planes(); ++plane) {
        attributes.insert(attributes.end(), {fdAt[plane], buffer.fd(plane), offsetAt[plane],
                                             static_cast<EGLint>(buffer.offset(plane)), pitchAt[plane],
                                             static_cast<EGLint>(buffer.stride(plane))});
        if (modifiers)
            attributes.insert(attributes.end(), {lowAt[plane], static_cast<EGLint>(buffer.modifier() & 0xffffffffu),
                                                 highAt[plane], static_cast<EGLint>(buffer.modifier() >> 32)});
    }
    attributes.push_back(EGL_NONE);
    const EGLImageKHR image = createImage(display, EGL_NO_CONTEXT, EGL_LINUX_DMA_BUF_EXT, nullptr, attributes.data());
    if (image == EGL_NO_IMAGE_KHR) {
        std::fprintf(stderr, "window pictures: EGL refused a GPU buffer (error %#x)\n", eglGetError());
        return 0;
    }
    while (glGetError() != GL_NO_ERROR) {}
    GLuint texture = 0;
    glGenTextures(1, &texture);
    glBindTexture(GL_TEXTURE_2D, texture);
    // No mipmaps: the storage belongs to the buffer.
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    bindImage(GL_TEXTURE_2D, image);
    destroyImage(display, image);  // the texture keeps what it needs
    if (glGetError() != GL_NO_ERROR) {
        std::fprintf(stderr, "window pictures: OpenGL could not use a GPU buffer\n");
        glDeleteTextures(1, &texture);
        return 0;
    }
    return texture;
}

GLuint Renderer::pictureTexture(const Image& image) {
    const int pictureWidth = image.size;
    const int pictureHeight = image.height ? image.height : image.size;
    if (auto found = pictureCache_.find(image.id); found != pictureCache_.end()) {
        CachedPicture& cached = found->second;
        cached.lastUse = ++useCounter_;
        if (!image.dma && cached.version != image.version) {
            // The same picture, changed: upload it over the old one.
            glBindTexture(GL_TEXTURE_2D, cached.texture);
            if (cached.width == pictureWidth && cached.height == pictureHeight) {
                glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, pictureWidth, pictureHeight, GL_RGBA, GL_UNSIGNED_BYTE,
                                image.pixels.data());
            } else {
                glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, pictureWidth, pictureHeight, 0, GL_RGBA, GL_UNSIGNED_BYTE,
                             image.pixels.data());
            }
            glGenerateMipmap(GL_TEXTURE_2D);
            cached.version = image.version;
            cached.width = pictureWidth;
            cached.height = pictureHeight;
        }
        return cached.texture;
    }
    if (pictureCache_.size() >= pictureCacheLimit) {
        const auto oldest = std::ranges::min_element(
            pictureCache_, {}, [](const auto& entry) { return entry.second.lastUse; });
        glDeleteTextures(1, &oldest->second.texture);
        pictureCache_.erase(oldest);
    }

    if (image.dma) {
        // A failed import is cached too (as texture 0), so it is not retried every frame.
        const GLuint imported = importBuffer(*image.dma);
        pictureCache_[image.id] = {imported, ++useCounter_, image.version, pictureWidth, pictureHeight, true};
        return imported;
    }

    GLuint texture = 0;
    glGenTextures(1, &texture);
    glBindTexture(GL_TEXTURE_2D, texture);
    // Mipmaps keep the small thumbnail smooth when scaled far down.
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR_MIPMAP_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, image.size, image.height ? image.height : image.size, 0,
                 GL_RGBA, GL_UNSIGNED_BYTE, image.pixels.data());
    glGenerateMipmap(GL_TEXTURE_2D);
    pictureCache_[image.id] = {texture, ++useCounter_, image.version, pictureWidth, pictureHeight};
    return texture;
}

void Renderer::text(const Rect& box, const std::string& content, const TextStyle& style,
                    float opacity, bool alignLeft) {
    if (content.empty() || opacity <= 0.0f) return;
    const int maxWidth = static_cast<int>(std::floor(box.width * scaleX_));
    if (maxWidth <= 0) return;
    // Icons are never shortened to an ellipsis.
    const CachedText& cached = cachedText(content, style, style.icon ? 0 : maxWidth);
    flush();

    // Whole real pixels, so the glyphs are not resampled and stay crisp.
    const float x = std::round(alignLeft ? box.x * scaleX_ - cached.startX
                                         : (box.x + box.width / 2) * scaleX_ - cached.anchorX);
    const float y = style.top ? std::round(box.y * scaleY_)
                              : std::round((box.y + box.height / 2) * scaleY_ - cached.anchorY);

    glUseProgram(textProgram_);
    glBindTexture(GL_TEXTURE_2D, cached.texture);
    glUniform4f(textRectLocation_, x, y, static_cast<float>(cached.width),
                static_cast<float>(cached.height));
    glUniform1f(textOpacityLocation_, opacity);
    glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
}

const Renderer::CachedText& Renderer::cachedText(const std::string& content,
                                                 const TextStyle& style, int maxWidth) {
    const auto byte = [](float value) {
        return static_cast<std::uint32_t>(std::lround(value * 255.0f));
    };
    const std::uint32_t color = byte(style.color.r) << 24 | byte(style.color.g) << 16 |
                                byte(style.color.b) << 8 | byte(style.color.a);
    const std::uint32_t lit = byte(style.litColor.r) << 24 | byte(style.litColor.g) << 16 |
                              byte(style.litColor.b) << 8 | byte(style.litColor.a);
    const TextKey key{content,    style.family, style.size, style.weight,
                      style.icon, color,        scaleY_,    maxWidth, style.maxLines,
                      style.litBytes, style.litBytes ? lit : 0, style.top};

    if (auto found = textCache_.find(key); found != textCache_.end()) {
        found->second.lastUse = ++useCounter_;
        return found->second;
    }

    // Old clock strings would pile up otherwise.
    if (textCache_.size() >= textCacheLimit) {
        const auto oldest = std::ranges::min_element(
            textCache_, {}, [](const auto& entry) { return entry.second.lastUse; });
        glDeleteTextures(1, &oldest->second.texture);
        textCache_.erase(oldest);
    }

    const TextBitmap bitmap = rasterizer_.rasterize(content, style, scaleY_, maxWidth);
    GLuint texture = 0;
    glGenTextures(1, &texture);
    glBindTexture(GL_TEXTURE_2D, texture);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, bitmap.width, bitmap.height, 0, GL_RGBA,
                 GL_UNSIGNED_BYTE, bitmap.pixels.data());

    const CachedText entry{texture,        bitmap.width,   bitmap.height, bitmap.anchorX,
                           bitmap.anchorY, bitmap.startX,  ++useCounter_};
    return textCache_.emplace(key, entry).first->second;
}

float Renderer::textWidth(const std::string& content, const TextStyle& style) const {
    if (content.empty()) return 0;
    // Laying text out is the costly part, and the bar asks again on every frame.
    // Colours do not change a width, so they are left out of the key.
    std::string key = std::format("{}|{}|{}|{}|{}|{}|", style.family, style.size, style.weight,
                                  style.icon, style.maxLines, style.top);
    key += content;
    if (const auto found = widthCache_.find(key); found != widthCache_.end()) return found->second;
    if (widthCache_.size() >= 512) widthCache_.clear();
    const float width = static_cast<float>(rasterizer_.rasterize(content, style, 1.0f, 0).width);
    widthCache_.emplace(std::move(key), width);
    return width;
}
