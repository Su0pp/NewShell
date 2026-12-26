#include "egl.hpp"

#include <EGL/eglext.h>

#include <format>
#include <stdexcept>
#include <string_view>
#include <vector>

namespace {

[[noreturn]] void fail(const char* what) {
    throw std::runtime_error(std::format("{} failed (EGL error {:#x})", what, eglGetError()));
}

}  // namespace

Egl::Egl(wl_display* display) {
    display_ = eglGetPlatformDisplay(EGL_PLATFORM_WAYLAND_KHR, display, nullptr);
    if (display_ == EGL_NO_DISPLAY) fail("eglGetPlatformDisplay");

    try {
        if (!eglInitialize(display_, nullptr, nullptr)) fail("eglInitialize");
        if (!eglBindAPI(EGL_OPENGL_ES_API)) fail("eglBindAPI");

        const EGLint attributes[] = {
            EGL_SURFACE_TYPE,    EGL_WINDOW_BIT,
            EGL_RENDERABLE_TYPE, EGL_OPENGL_ES3_BIT,
            EGL_RED_SIZE,        8,
            EGL_GREEN_SIZE,      8,
            EGL_BLUE_SIZE,       8,
            EGL_ALPHA_SIZE,      8,
            EGL_NONE,
        };
        EGLint count = 0;
        if (!eglChooseConfig(display_, attributes, nullptr, 0, &count) || count == 0)
            fail("eglChooseConfig");
        std::vector<EGLConfig> configs(count);
        eglChooseConfig(display_, attributes, configs.data(), count, &count);

        // EGL may list deeper formats (10-bit) first; prefer plain RGBA8888.
        config_ = configs.front();
        for (EGLConfig candidate : configs) {
            EGLint red = 0, alpha = 0;
            eglGetConfigAttrib(display_, candidate, EGL_RED_SIZE, &red);
            eglGetConfigAttrib(display_, candidate, EGL_ALPHA_SIZE, &alpha);
            if (red == 8 && alpha == 8) {
                config_ = candidate;
                break;
            }
        }

        const EGLint contextAttributes[] = {EGL_CONTEXT_MAJOR_VERSION, 3, EGL_NONE};
        context_ = eglCreateContext(display_, config_, EGL_NO_CONTEXT, contextAttributes);
        if (context_ == EGL_NO_CONTEXT) fail("eglCreateContext");

        // The two extensions differ only in name.
        const char* listed = eglQueryString(display_, EGL_EXTENSIONS);
        const auto offers = [extensions = std::string_view(listed ? listed : "")](
                                std::string_view extension) {
            return extensions.find(extension) != std::string_view::npos;
        };
        const char* name = nullptr;
        if (offers("EGL_KHR_swap_buffers_with_damage")) {
            name = "eglSwapBuffersWithDamageKHR";
        } else if (offers("EGL_EXT_swap_buffers_with_damage")) {
            name = "eglSwapBuffersWithDamageEXT";
        }
        if (name) {
            swapWithDamage_ =
                reinterpret_cast<PFNEGLSWAPBUFFERSWITHDAMAGEKHRPROC>(eglGetProcAddress(name));
        }
    } catch (...) {
        release();
        throw;
    }
}

Egl::~Egl() { release(); }

void Egl::release() {
    if (display_ == EGL_NO_DISPLAY) return;
    eglMakeCurrent(display_, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT);
    if (context_ != EGL_NO_CONTEXT) eglDestroyContext(display_, context_);
    eglTerminate(display_);
    eglReleaseThread();
    display_ = EGL_NO_DISPLAY;
}

EGLSurface Egl::createSurface(wl_egl_window* window) const {
    EGLSurface surface = eglCreatePlatformWindowSurface(display_, config_, window, nullptr);
    if (surface == EGL_NO_SURFACE) fail("eglCreatePlatformWindowSurface");
    return surface;
}

void Egl::destroySurface(EGLSurface surface) const {
    eglMakeCurrent(display_, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT);
    eglDestroySurface(display_, surface);
}

void Egl::makeCurrent(EGLSurface surface) const {
    if (!eglMakeCurrent(display_, surface, surface, context_)) fail("eglMakeCurrent");
    // Never block inside eglSwapBuffers: frame callbacks do the pacing, so a
    // hidden or powered-off monitor cannot stall the whole shell.
    eglSwapInterval(display_, 0);
}

bool Egl::makeCurrentSurfaceless() const {
    return eglMakeCurrent(display_, EGL_NO_SURFACE, EGL_NO_SURFACE, context_) == EGL_TRUE;
}

void Egl::swap(EGLSurface surface, std::span<const EGLint> damage) const {
    if (beforeSwap_) beforeSwap_();
    if (swapWithDamage_ && !damage.empty()) {
        if (!swapWithDamage_(display_, surface, const_cast<EGLint*>(damage.data()),
                             static_cast<EGLint>(damage.size() / 4)))
            fail("eglSwapBuffersWithDamage");
    } else if (!eglSwapBuffers(display_, surface)) {
        fail("eglSwapBuffers");
    }
}
