#pragma once
#ifndef ASI_OVERLAY
#include "Disabled.hpp"
#else
#include "Overlay.hpp"
#include <GL/gl.h>
#include "backends/imgui_impl_opengl3.h"

namespace asi_overlay
{
    void AbandonOpenGL();

    // Compile OverlayOpenGL.cpp in place of imgui_impl_opengl3.cpp. Call Present just before
    // SwapBuffers with the drawable current. Shut down while current before wglDeleteContext.
    // Call ContextLost instead after a reset, even if the HGLRC value will be reused.
    class OpenGLOverlay : public Overlay
    {
    public:
        void Present(HDC dc, HMODULE module, HWND input = nullptr)
        {
            auto current = wglGetCurrentContext();
            if (!current || !dc || dc != wglGetCurrentDC()) return;
            auto drawable = WindowFromDC(dc);
            if (!input) input = drawable;
            if (!input) return;
            if (context && (owner != current || window != input)) ShutdownRenderer();
            if (!context)
            {
                auto version = reinterpret_cast<const char*>(glGetString(GL_VERSION));
                if (!version || *version < '3' || !Initialize(input, module)) return;
                owner = current;
            }
            Scope scope(*this);
            if (copy.texture && !WantsPicture()) ReleasePicture(true);
            RECT area{};
            if (!IsOpen() || !GetClientRect(drawable, &area) || !area.right || !area.bottom) return;
            if (!started)
            {
                if (!ImGui_ImplOpenGL3_Init("#version 130")) return;
                started = true;
                ImGui_ImplOpenGL3_SetClipOrigin(0);
            }
            SavedState state;
            if (WantsPicture()) CopyPicture(state, area.right, area.bottom);
            ImGui_ImplOpenGL3_NewFrame();
            NewFrame(float(area.right), float(area.bottom), true);
            ImGui_ImplOpenGL3_RenderDrawData(ImGui::GetDrawData());
        }

        void ShutdownRenderer() { Stop(owner == wglGetCurrentContext()); }
        void ContextLost() { Stop(false); }

    private:
        HGLRC owner = nullptr;
        bool started = false;

        void Stop(bool current)
        {
            if (!context) return;
            Scope scope(*this);
            SetOpen(false);
            ReleasePicture(current);
            if (started)
            {
                if (current) ImGui_ImplOpenGL3_Shutdown();
                else AbandonOpenGL();
            }
            started = false;
            owner = nullptr;
            if (scope.previous == context) scope.previous = nullptr;
            Shutdown();
        }

        // The backend saves the VAO, program, active texture, sampler and common raster state.
        // Its non-indexed blend calls also overwrite the other draw buffers.
        struct SavedState
        {
            using Bind = void (APIENTRY*)(GLenum, GLuint);
            using Mask = void (APIENTRY*)(GLuint, GLboolean, GLboolean, GLboolean, GLboolean);
            using Query = void (APIENTRY*)(GLenum, GLuint, GLint*);
            using Equation = void (APIENTRY*)(GLuint, GLenum, GLenum);
            using Factors = void (APIENTRY*)(GLuint, GLenum, GLenum, GLenum, GLenum);
            Bind framebuffer = Bind(wglGetProcAddress("glBindFramebuffer"));
            Bind buffer = Bind(wglGetProcAddress("glBindBuffer"));
            Bind enable = Bind(wglGetProcAddress("glEnablei"));
            Bind disable = Bind(wglGetProcAddress("glDisablei"));
            Mask mask = Mask(wglGetProcAddress("glColorMaski"));
            Query query = Query(wglGetProcAddress("glGetIntegeri_v"));
            Equation equation = Equation(wglGetProcAddress("glBlendEquationSeparatei"));
            Factors factors = Factors(wglGetProcAddress("glBlendFuncSeparatei"));
            static constexpr GLenum DrawFramebuffer = 0x8CA9, UnpackBuffer = 0x88EC, Srgb = 0x8DB9, Discard = 0x8C89;
            static constexpr GLenum store[] = { GL_UNPACK_ALIGNMENT, GL_UNPACK_ROW_LENGTH, GL_UNPACK_SKIP_ROWS, GL_UNPACK_SKIP_PIXELS };
            static constexpr GLenum blend[] = { 0x8009, 0x883D, 0x80C9, 0x80C8, 0x80CB, 0x80CA };
            struct Target { GLint enabled{}, values[6]{}; };
            std::vector<Target> targets;
            GLint fbo{}, unpack{}, draw{}, color[4]{}, pixels[4]{};
            GLboolean srgb = glIsEnabled(Srgb), discard = glIsEnabled(Discard);

            SavedState()
            {
                GLint count = 0, major = 0;
                glGetIntegerv(0x8824, &count);
                glGetIntegerv(0x821B, &major);
                if (major < 4) equation = nullptr;
                targets.resize(count);
                for (GLuint i = 0; i < targets.size(); ++i)
                {
                    query(GL_BLEND, i, &targets[i].enabled);
                    if (equation && factors)
                        for (int j = 0; j < 6; ++j) query(blend[j], i, &targets[i].values[j]);
                }
                glGetIntegerv(0x8CA6, &fbo);
                framebuffer(DrawFramebuffer, 0);
                glGetIntegerv(GL_DRAW_BUFFER, &draw);
                glDrawBuffer(GL_BACK);
                glGetIntegerv(0x88EF, &unpack);
                buffer(UnpackBuffer, 0);
                for (int i = 0; i < 4; ++i)
                {
                    glGetIntegerv(store[i], &pixels[i]);
                    glPixelStorei(store[i], i ? 0 : 1);
                }
                query(GL_COLOR_WRITEMASK, 0, color);
                mask(0, true, true, true, true);
                glDisable(Srgb);
                glDisable(Discard);
            }

            ~SavedState()
            {
                for (GLuint i = 0; i < targets.size(); ++i)
                {
                    (targets[i].enabled ? enable : disable)(GL_BLEND, i);
                    if (equation && factors)
                    {
                        auto v = targets[i].values;
                        equation(i, v[0], v[1]);
                        factors(i, v[2], v[3], v[4], v[5]);
                    }
                }
                mask(0, color[0] != 0, color[1] != 0, color[2] != 0, color[3] != 0);
                if (srgb) glEnable(Srgb);
                if (discard) glEnable(Discard);
                for (int i = 0; i < 4; ++i) glPixelStorei(store[i], pixels[i]);
                buffer(UnpackBuffer, unpack);
                glDrawBuffer(draw);
                framebuffer(DrawFramebuffer, fbo);
            }
        };

        struct Image
        {
            GLuint texture{}, fbo{};
        };
        Image copy, resolved;
        int width{}, height{};

        void ReleasePicture(bool current)
        {
            if (current && (copy.fbo || resolved.fbo))
            {
                auto remove = reinterpret_cast<void (APIENTRY*)(GLsizei, const GLuint*)>(wglGetProcAddress("glDeleteFramebuffers"));
                GLuint frames[]{ copy.fbo, resolved.fbo }, ids[]{ copy.texture, resolved.texture };
                remove(2, frames);
                glDeleteTextures(2, ids);
            }
            copy = resolved = {};
            picture = ImTextureID_Invalid;
        }

        void CopyPicture(SavedState& state, int w, int h)
        {
            constexpr GLenum read = 0x8CA8, draw = SavedState::DrawFramebuffer, attachment = 0x8CE0;
            auto generate = reinterpret_cast<void (APIENTRY*)(GLsizei, GLuint*)>(wglGetProcAddress("glGenFramebuffers"));
            auto attach = reinterpret_cast<void (APIENTRY*)(GLenum, GLenum, GLenum, GLuint, GLint)>(wglGetProcAddress("glFramebufferTexture2D"));
            auto status = reinterpret_cast<GLenum (APIENTRY*)(GLenum)>(wglGetProcAddress("glCheckFramebufferStatus"));
            auto blit = reinterpret_cast<void (APIENTRY*)(GLint, GLint, GLint, GLint, GLint, GLint, GLint, GLint, GLbitfield, GLenum)>(
                wglGetProcAddress("glBlitFramebuffer"));
            GLint prior{}, buffer{}, texture{}, samples{};
            glGetIntegerv(0x8CAA, &prior);
            glGetIntegerv(GL_TEXTURE_BINDING_2D, &texture);
            glGetIntegerv(0x80A9, &samples);
            state.framebuffer(read, 0);
            glGetIntegerv(GL_READ_BUFFER, &buffer);
            glReadBuffer(GL_BACK);
            auto scissor = glIsEnabled(GL_SCISSOR_TEST);
            if (scissor) glDisable(GL_SCISSOR_TEST);
            if (width != w || height != h || bool(samples) != bool(resolved.texture))
            {
                ReleasePicture(true);
                width = w;
                height = h;
            }
            auto bind = [&](Image& image, int x, int y)
            {
                if (!image.fbo)
                {
                    generate(1, &image.fbo);
                    if (!image.fbo) return false;
                    state.framebuffer(draw, image.fbo);
                    glGenTextures(1, &image.texture);
                    if (!image.texture) return false;
                    glBindTexture(GL_TEXTURE_2D, image.texture);
                    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
                    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
                    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGB8, x, y, 0, GL_RGB, GL_UNSIGNED_BYTE, nullptr);
                    attach(draw, attachment, GL_TEXTURE_2D, image.texture, 0);
                    return status(draw) == 0x8CD5;
                }
                state.framebuffer(draw, image.fbo);
                return true;
            };
            // Resolve at the original size before filtering and flipping to top-down rows.
            bool ok = !samples || bind(resolved, w, h);
            if (ok && samples)
            {
                blit(0, 0, w, h, 0, 0, w, h, GL_COLOR_BUFFER_BIT, GL_NEAREST);
                state.framebuffer(read, resolved.fbo);
            }
            int x = std::max(1, w / 2), y = std::max(1, h / 2);
            if (ok && bind(copy, x, y))
            {
                blit(0, h, w, 0, 0, 0, x, y, GL_COLOR_BUFFER_BIT, GL_LINEAR);
                picture = copy.texture;
            }
            else ReleasePicture(true);
            state.framebuffer(draw, 0);
            state.framebuffer(read, 0);
            glReadBuffer(buffer);
            state.framebuffer(read, prior);
            glBindTexture(GL_TEXTURE_2D, texture);
            if (scissor) glEnable(GL_SCISSOR_TEST);
        }
    };
}
#endif
