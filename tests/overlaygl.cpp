#define NOMINMAX
#include "../overlay/OverlayOpenGL.hpp"
#include "check.h"
#include "overlaypicture.h"

namespace
{
    struct GLWindow
    {
        HWND hwnd = CreateWindowW(L"STATIC", L"", WS_POPUP, 0, 0, 960, 540, nullptr, nullptr, nullptr, nullptr);
        HDC dc = GetDC(hwnd);
        HGLRC rc{};

        bool Start(bool core)
        {
            PIXELFORMATDESCRIPTOR desc{ sizeof(desc), 1, PFD_DRAW_TO_WINDOW | PFD_SUPPORT_OPENGL | PFD_DOUBLEBUFFER,
                PFD_TYPE_RGBA, BYTE(core ? 32 : 24) };
            if (!SetPixelFormat(dc, ChoosePixelFormat(dc, &desc), &desc)) return false;
            rc = wglCreateContext(dc);
            if (!rc || !wglMakeCurrent(dc, rc)) return false;
            if (core)
            {
                auto create = reinterpret_cast<HGLRC (WINAPI*)(HDC, HGLRC, const int*)>(wglGetProcAddress("wglCreateContextAttribsARB"));
                int attrs[]{ 0x2091, 3, 0x2092, 2, 0x9126, 1, 0 };
                auto next = create ? create(dc, nullptr, attrs) : nullptr;
                if (!next || !wglMakeCurrent(dc, next)) return false;
                wglDeleteContext(rc);
                rc = next;
            }
            auto version = glGetString(GL_VERSION);
            if (!version || *version < '3') return false;
            std::printf("  OpenGL %s\n", version);
            return true;
        }

        ~GLWindow()
        {
            if (rc == wglGetCurrentContext()) wglMakeCurrent(nullptr, nullptr);
            if (rc) wglDeleteContext(rc);
            ReleaseDC(hwnd, dc);
            DestroyWindow(hwnd);
        }

        size_t Frame(asi_overlay::OpenGLOverlay& overlay, overlay_picture::Image* image = nullptr)
        {
            auto gen = reinterpret_cast<void (APIENTRY*)(GLsizei, GLuint*)>(wglGetProcAddress("glGenFramebuffers"));
            auto bind = reinterpret_cast<void (APIENTRY*)(GLenum, GLuint)>(wglGetProcAddress("glBindFramebuffer"));
            auto del = reinterpret_cast<void (APIENTRY*)(GLsizei, const GLuint*)>(wglGetProcAddress("glDeleteFramebuffers"));
            auto samplerGen = reinterpret_cast<decltype(gen)>(wglGetProcAddress("glGenSamplers"));
            auto samplerBind = reinterpret_cast<decltype(bind)>(wglGetProcAddress("glBindSampler"));
            auto samplerDelete = reinterpret_cast<decltype(del)>(wglGetProcAddress("glDeleteSamplers"));
            auto clip = reinterpret_cast<decltype(bind)>(wglGetProcAddress("glClipControl"));
            GLint major{}, minor{};
            glGetIntegerv(0x821B, &major);
            glGetIntegerv(0x821C, &minor);
            GLuint sampler{};
            if (major * 10 + minor >= 33)
            {
                samplerGen(1, &sampler);
                samplerBind(0, sampler);
            }
            if (major * 10 + minor >= 45) clip(0x8CA2, 0x935F); // upper left, zero to one
            GLuint fbo{};
            gen(1, &fbo);
            glColorMask(1, 1, 1, 1);
            RECT area{};
            GetClientRect(hwnd, &area);
            glDisable(0x8DB9);
            glClearColor(image ? 200 / 255.f : 0, 0, 0, 0);
            glClear(GL_COLOR_BUFFER_BIT);
            if (image)
            {
                glEnable(GL_SCISSOR_TEST);
                glScissor(area.right / 2, 0, area.right / 2, area.bottom);
                glClearColor(0, 200 / 255.f, 0, 0);
                glClear(GL_COLOR_BUFFER_BIT);
                bind(0x8CA8, fbo);
            }
            bind(0x8CA9, fbo);
            glEnable(0x8DB9);
            glColorMask(0, 1, 0, 0);
            glPixelStorei(GL_UNPACK_ALIGNMENT, 8);
            glPixelStorei(GL_UNPACK_ROW_LENGTH, 39);
            glPixelStorei(GL_UNPACK_SKIP_ROWS, 7);
            glViewport(11, 12, 123, 124);
            overlay.Present(dc, GetModuleHandleW(nullptr));
            GLint v[4]{};
            glGetIntegerv(0x8CA6, v);
            CHECK(GLuint(v[0]) == fbo);
            CHECK(glIsEnabled(0x8DB9));
            glGetIntegerv(GL_COLOR_WRITEMASK, v);
            CHECK(!v[0] && v[1] && !v[2] && !v[3]);
            glGetIntegerv(GL_VIEWPORT, v);
            CHECK(v[0] == 11 && v[1] == 12 && v[2] == 123 && v[3] == 124);
            glGetIntegerv(GL_UNPACK_ALIGNMENT, v);
            CHECK(v[0] == 8);
            glGetIntegerv(GL_UNPACK_ROW_LENGTH, v);
            CHECK(v[0] == 39);
            glGetIntegerv(GL_UNPACK_SKIP_ROWS, v);
            CHECK(v[0] == 7);
            if (sampler)
            {
                glGetIntegerv(0x8919, v);
                CHECK(GLuint(v[0]) == sampler);
                samplerDelete(1, &sampler);
            }
            if (major * 10 + minor >= 45)
            {
                glGetIntegerv(0x935C, v);
                CHECK(v[0] == 0x8CA2);
                glGetIntegerv(0x935D, v);
                CHECK(v[0] == 0x935F);
            }
            if (image)
            {
                glGetIntegerv(0x8CAA, v);
                CHECK(GLuint(v[0]) == fbo);
                CHECK(glIsEnabled(GL_SCISSOR_TEST));
                glDisable(GL_SCISSOR_TEST);
                bind(0x8CA8, 0);
            }
            bind(0x8CA9, 0);
            del(1, &fbo);
            std::vector<unsigned> pixels(area.right * area.bottom);
            glReadPixels(0, 0, area.right, area.bottom, GL_RGBA, GL_UNSIGNED_BYTE, pixels.data());
            if (image)
            {
                image->resize(pixels.size());
                for (int y = 0; y < area.bottom; ++y)
                    for (int x = 0; x < area.right; ++x)
                    {
                        unsigned c = pixels[(area.bottom - 1 - y) * area.right + x];
                        (*image)[y * area.right + x] = ((c & 255) << 16) | (c & 0xff00) | ((c >> 16) & 255);
                    }
            }
            CHECK(glGetError() == GL_NO_ERROR);
            SwapBuffers(dc);
            return std::count_if(pixels.begin(), pixels.end(), [](unsigned c) { return c & 0xffffff; });
        }
    };
}

TEST_CASE("overlay: OpenGL state, resize, context loss and replacement")
{
    asi_overlay::OpenGLOverlay overlay;
    for (bool core : { false, true })
    {
        GLWindow gl;
        if (!gl.Start(core))
        {
            std::printf("  No OpenGL %s, skipping\n", core ? "3.2 core" : "3 compatibility");
            continue;
        }
        CHECK(gl.Frame(overlay) == 0);
        overlay.SetOpen(true);
        gl.Frame(overlay);
        CHECK(gl.Frame(overlay) > 10000);
        SetWindowPos(gl.hwnd, nullptr, 0, 0, 800, 600, SWP_NOZORDER | SWP_NOACTIVATE);
        CHECK(gl.Frame(overlay) > 10000);
        overlay.SetOpen(false);
        CHECK(gl.Frame(overlay) == 0);
        if (!core) overlay.ContextLost();
        else overlay.ShutdownRenderer();
        CHECK(!overlay.context);
    }
}

void overlay_picture::OpenGL()
{
    for (bool core : { false, true })
    {
        GLWindow gl;
        if (!gl.Start(core))
        {
            std::printf("  no OpenGL device, skipped\n");
            continue;
        }
        asi_overlay::OpenGLOverlay overlay;
        SetWindowPos(gl.hwnd, nullptr, 0, 0, Width, Height, SWP_NOZORDER | SWP_NOACTIVATE);
        auto frame = [&]
        {
            Image image;
            gl.Frame(overlay, &image);
            REQUIRE(image.size() == Width * Height);
            return image;
        };
        Check(overlay, core ? "gl-core" : "gl", frame);
        overlay.framed = true;
        frame();
        SetWindowPos(gl.hwnd, nullptr, 0, 0, 800, 600, SWP_NOZORDER | SWP_NOACTIVATE);
        CHECK(gl.Frame(overlay) > 10000);
        CHECK(overlay.picture != ImTextureID_Invalid);
        overlay.SetOpen(false);
        gl.Frame(overlay);
        CHECK(overlay.picture == ImTextureID_Invalid);
        overlay.ShutdownRenderer();
    }
}
