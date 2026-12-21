#pragma once
#ifndef ASI_OVERLAY
#include "Disabled.hpp"
#else
#include "Overlay.hpp"
#include <bit>
#include <emmintrin.h>

#ifdef _MSC_VER
#pragma runtime_checks("", off)
#pragma optimize("gt", on)
#endif
namespace asi_overlay
{
    class SoftwareOverlay : public Overlay
    {
    public:
        // bits points to the first visible row. A bottom-up image has negative pitch.
        void Present(HWND hwnd, HMODULE module, void* bits, int pitch, int width, int height, uint32_t red, uint32_t green, uint32_t blue)
        {
            if (!context)
            {
                if (!hwnd || !Initialize(hwnd, module)) return;
                Scope scope(*this);
                auto& io = ImGui::GetIO();
                io.BackendRendererName = "OverlaySoftware";
                io.BackendFlags |= ImGuiBackendFlags_RendererHasTextures | ImGuiBackendFlags_RendererHasVtxOffset;
            }
            if (copy.Pixels && !WantsPicture()) BeforeReset();
            if (!IsOpen() || !bits || width <= 0 || height <= 0 || !red || !green || !blue) return;
            Scope scope(*this);
            if (WantsPicture())
            {
                if ((red | green | blue) > 65535) CopyPicture<uint32_t>(bits, pitch, width, height, red, green, blue);
                else CopyPicture<uint16_t>(bits, pitch, width, height, red, green, blue);
            }
            NewFrame();
            auto data = ImGui::GetDrawData();
            ScaleD3D9DrawData(data, float(width), float(height));
            Draw(data, bits, pitch, width, height, red, green, blue);
        }

        void BeforeReset()
        {
            copy.DestroyPixels();
            picture = ImTextureID_Invalid;
        }
        void ShutdownRenderer()
        {
            if (!context) return;
            Scope scope(*this);
            BeforeReset();
            for (auto texture : ImGui::GetPlatformIO().Textures)
            {
                texture->SetTexID(ImTextureID_Invalid);
                texture->SetStatus(ImTextureStatus_Destroyed);
            }
            auto& io = ImGui::GetIO();
            io.BackendRendererName = nullptr;
            io.BackendFlags &= ~(ImGuiBackendFlags_RendererHasTextures | ImGuiBackendFlags_RendererHasVtxOffset);
            if (scope.previous == context) scope.previous = nullptr;
            Shutdown();
        }

        static void Draw(ImDrawData* data, void* bits, int pitch, int width, int height, unsigned r, unsigned g, unsigned b)
        {
            if (!data) return;
            // Keep the atlas in ImGui's own storage. Updates are already visible here.
            if (data->Textures)
                for (auto texture : *data->Textures)
                {
                    if (texture->Status == ImTextureStatus_WantDestroy)
                    {
                        texture->SetTexID(ImTextureID_Invalid);
                        texture->SetStatus(ImTextureStatus_Destroyed);
                    }
                    else if (texture->Status == ImTextureStatus_WantCreate || texture->Status == ImTextureStatus_WantUpdates)
                    {
                        texture->SetTexID(ImTextureID(uintptr_t(texture)));
                        texture->SetStatus(ImTextureStatus_OK);
                    }
                }
            Target target{ static_cast<BYTE*>(bits), pitch, Channel(r), Channel(g), Channel(b) };
            if ((r | g | b) > 65535) target.Render<uint32_t>(data, width, height);
            else target.Render<uint16_t>(data, width, height);
        }

    private:
        struct Channel
        {
            unsigned mask, shift, drop;
            explicit Channel(unsigned m) : mask(m), shift(std::countr_zero(m)), drop(8 - std::popcount(m)) {}
            unsigned Pack(unsigned value) const { return ((value & 255) >> drop) << shift; }
        };

        ImTextureData copy;

        template<class Pixel>
        void CopyPicture(void* bits, int pitch, int width, int height, unsigned r, unsigned g, unsigned b)
        {
            int w = std::max(1, width / 2), h = std::max(1, height / 2);
            if (!copy.Pixels || copy.Width != w || copy.Height != h)
            {
                BeforeReset();
                if (size_t(w) > SIZE_MAX / 4 / h) return;
                copy.Pixels = static_cast<unsigned char*>(IM_ALLOC(size_t(w) * h * 4));
                if (!copy.Pixels) return;
                copy.Width = w;
                copy.Height = h;
                copy.BytesPerPixel = 4;
            }
            Channel red(r), green(g), blue(b);
            auto out = reinterpret_cast<unsigned*>(copy.Pixels);
            for (int y = 0; y < h; ++y)
            {
                auto a = reinterpret_cast<const Pixel*>(static_cast<BYTE*>(bits) + ptrdiff_t(2 * y) * pitch);
                auto btm = height > 1 ? reinterpret_cast<const Pixel*>(reinterpret_cast<const BYTE*>(a) + pitch) : a;
                for (int x = 0; x < w; ++x)
                {
                    int i = 2 * x, j = width > 1 ? i + 1 : i;
                    auto average = [&](Channel c)
                    {
                        unsigned sum = ((a[i] & c.mask) >> c.shift) + ((a[j] & c.mask) >> c.shift) +
                            ((btm[i] & c.mask) >> c.shift) + ((btm[j] & c.mask) >> c.shift);
                        unsigned maxValue = c.mask >> c.shift;
                        return (sum * 255 + 2 * maxValue) / (4 * maxValue);
                    };
                    *out++ = 0xff000000 | average(red) | (average(green) << 8) | (average(blue) << 16);
                }
            }
            picture = ImTextureID(uintptr_t(&copy));
        }

        struct Target
        {
            BYTE* bits;
            int pitch;
            Channel red, green, blue;
            int left{}, top{}, right{}, bottom{};
            ImTextureData* texture{};

            static unsigned Mix(unsigned a, unsigned b, unsigned t)
            {
                constexpr unsigned pairs = 0xff00ff;
                auto pair = [=](unsigned x, unsigned y)
                {
                    return (((x & pairs) * (256 - t) + (y & pairs) * t + 0x800080) >> 8) & pairs;
                };
                return pair(a, b) | (pair(a >> 8, b >> 8) << 8);
            }

            unsigned Sample(float u, float v) const
            {
                int w = texture->Width, h = texture->Height;
                float x = std::clamp(u * w - 0.5f, 0.f, float(w - 1));
                float y = std::clamp(v * h - 0.5f, 0.f, float(h - 1));
                int i = int(x), j = int(y);
                auto get = [&](int p, int q)
                {
                    int n = q * w + p;
                    return texture->BytesPerPixel == 1 ? 0xffffffu | (unsigned(texture->Pixels[n]) << 24) :
                        reinterpret_cast<const unsigned*>(texture->Pixels)[n];
                };
                unsigned tx = unsigned((x - i) * 256), ty = unsigned((y - j) * 256);
                if (!tx && !ty) return get(i, j);
                int k = std::min(i + 1, w - 1), l = std::min(j + 1, h - 1);
                return Mix(Mix(get(i, j), get(k, j), tx), Mix(get(i, l), get(k, l), tx), ty);
            }

            static unsigned Tint(unsigned color, unsigned sample)
            {
                if (sample == 0xffffffff) return color;
                unsigned result = 0;
                for (int s = 0; s < 32; s += 8)
                    result |= ((((color >> s) & 255) * ((sample >> s) & 255) + 127) / 255) << s;
                return result;
            }

            template<class Pixel> void Blend(Pixel& pixel, unsigned color) const
            {
                unsigned a = color >> 24;
                if (!a) return;
                unsigned dst = pixel;
                unsigned src = red.Pack(color) | green.Pack(color >> 8) | blue.Pack(color >> 16);
                if constexpr (sizeof(Pixel) == 4)
                {
                    unsigned mask = red.mask | green.mask | blue.mask;
                    pixel = Pixel((dst & ~mask) | (Mix(dst, src, a + (a >> 7)) & mask));
                }
                else
                {
                    auto channel = [&](Channel c)
                    {
                        return (((((src & c.mask) >> c.shift) * a + ((dst & c.mask) >> c.shift) * (255 - a) + 127) / 255) << c.shift);
                    };
                    pixel = Pixel(channel(red) | channel(green) | channel(blue));
                }
            }

            static int Start(float x) { return int(ceilf(x - 0.5f)); }
            // The translucent backdrop covers the entire image. Blend four pixels at once.
            void Span(uint32_t* row, int count, unsigned color) const
            {
                unsigned alpha = color >> 24;
                if (!alpha) return;
                unsigned src = red.Pack(color) | green.Pack(color >> 8) | blue.Pack(color >> 16);
                auto mask = _mm_set1_epi32(int(red.mask | green.mask | blue.mask));
                auto zero = _mm_setzero_si128();
                auto a = _mm_set1_epi16(short(alpha + (alpha >> 7)));
                auto inv = _mm_sub_epi16(_mm_set1_epi16(256), a);
                auto p = _mm_set1_epi32(int(src));
                auto bias = _mm_add_epi16(_mm_mullo_epi16(_mm_unpacklo_epi8(p, zero), a), _mm_set1_epi16(128));
                while (count >= 4)
                {
                    auto dest = _mm_loadu_si128(reinterpret_cast<const __m128i*>(row));
                    auto lo = _mm_add_epi16(_mm_mullo_epi16(_mm_unpacklo_epi8(dest, zero), inv), bias);
                    auto hi = _mm_add_epi16(_mm_mullo_epi16(_mm_unpackhi_epi8(dest, zero), inv), bias);
                    auto result = _mm_packus_epi16(_mm_srli_epi16(lo, 8), _mm_srli_epi16(hi, 8));
                    _mm_storeu_si128(reinterpret_cast<__m128i*>(row), _mm_or_si128(_mm_and_si128(mask, result), _mm_andnot_si128(mask, dest)));
                    row += 4;
                    count -= 4;
                }
                while (count-- > 0) Blend(*row++, color);
            }

            template<class Pixel> void Rectangle(const ImDrawVert& a, const ImDrawVert& c)
            {
                int x0 = std::max(left, Start(a.pos.x)), x1 = std::min(right, Start(c.pos.x));
                int y0 = std::max(top, Start(a.pos.y)), y1 = std::min(bottom, Start(c.pos.y));
                if (x1 <= x0 || y1 <= y0) return;
                float du = (c.uv.x - a.uv.x) / (c.pos.x - a.pos.x);
                float dv = (c.uv.y - a.uv.y) / (c.pos.y - a.pos.y);
                unsigned solid = Tint(a.col, Sample(a.uv.x, a.uv.y));
                for (int y = y0; y < y1; ++y)
                {
                    auto row = reinterpret_cast<Pixel*>(bits + ptrdiff_t(y) * pitch);
                    if (!du && !dv)
                    {
                        if constexpr (sizeof(Pixel) == 4) Span(row + x0, x1 - x0, solid);
                        else for (int x = x0; x < x1; ++x) Blend(row[x], solid);
                        continue;
                    }
                    float v = a.uv.y + (y + 0.5f - a.pos.y) * dv;
                    for (int x = x0; x < x1; ++x)
                        Blend(row[x], Tint(a.col, Sample(a.uv.x + (x + 0.5f - a.pos.x) * du, v)));
                }
            }

            // Edges on the same subpixel grid have exactly opposite signs in adjacent triangles.
            struct Edge
            {
                int64_t dx, dy, offset;
                Edge(ImVec2 a, ImVec2 b)
                {
                    int64_t x = llroundf(a.x * 256), y = llroundf(a.y * 256);
                    dx = llroundf(b.x * 256) - x;
                    dy = llroundf(b.y * 256) - y;
                    offset = dy * x - dx * y;
                }
                int64_t At(int64_t x, int64_t y) const { return dx * y - dy * x + offset; }
                bool Inside(int64_t n) const { return n > 0 || (!n && (dy < 0 || (!dy && dx > 0))); }
            };

            template<class Pixel> void Triangle(const ImDrawVert& a, const ImDrawVert& b, const ImDrawVert& c)
            {
                Edge u(b.pos, c.pos), v(c.pos, a.pos), w(a.pos, b.pos);
                auto area = u.At(llroundf(a.pos.x * 256), llroundf(a.pos.y * 256));
                if (!area) return;
                if (area < 0) return Triangle<Pixel>(a, c, b);
                int x0 = std::max(left, int(floorf(std::min({ a.pos.x, b.pos.x, c.pos.x }))));
                int x1 = std::min(right, int(ceilf(std::max({ a.pos.x, b.pos.x, c.pos.x }))));
                int y0 = std::max(top, int(floorf(std::min({ a.pos.y, b.pos.y, c.pos.y }))));
                int y1 = std::min(bottom, int(ceilf(std::max({ a.pos.y, b.pos.y, c.pos.y }))));
                for (int y = y0; y < y1; ++y)
                    for (int x = x0; x < x1; ++x)
                    {
                        int px = x * 256 + 128, py = y * 256 + 128;
                        auto i = u.At(px, py), j = v.At(px, py), k = w.At(px, py);
                        if (!u.Inside(i) || !v.Inside(j) || !w.Inside(k)) continue;
                        auto interpolate = [&](float p, float q, float r) { return (p * float(i) + q * float(j) + r * float(k)) / float(area); };
                        unsigned color = 0;
                        for (int s = 0; s < 32; s += 8)
                            color |= unsigned(interpolate(float((a.col >> s) & 255), float((b.col >> s) & 255), float((c.col >> s) & 255)) + 0.5f) << s;
                        auto sample = Sample(interpolate(a.uv.x, b.uv.x, c.uv.x), interpolate(a.uv.y, b.uv.y, c.uv.y));
                        Blend(reinterpret_cast<Pixel*>(bits + ptrdiff_t(y) * pitch)[x], Tint(color, sample));
                    }
            }

            template<class Pixel> void Render(ImDrawData* data, int width, int height)
            {
                auto origin = data->DisplayPos;
                for (auto list : data->CmdLists)
                    for (auto& cmd : list->CmdBuffer)
                    {
                        if (cmd.UserCallback)
                        {
                            if (cmd.UserCallback != ImDrawCallback_ResetRenderState) cmd.UserCallback(list, &cmd);
                            continue;
                        }
                        left = std::max(0, int(cmd.ClipRect.x - origin.x));
                        top = std::max(0, int(cmd.ClipRect.y - origin.y));
                        right = std::min(width, int(cmd.ClipRect.z - origin.x));
                        bottom = std::min(height, int(cmd.ClipRect.w - origin.y));
                        if (left >= right || top >= bottom || !cmd.ElemCount) continue;
                        texture = reinterpret_cast<ImTextureData*>(uintptr_t(cmd.GetTexID()));
                        if (!texture || !texture->Pixels) continue;
                        auto index = list->IdxBuffer.Data + cmd.IdxOffset;
                        auto vertex = [&](unsigned i)
                        {
                            auto p = list->VtxBuffer.Data[cmd.VtxOffset + index[i]];
                            p.pos.x -= origin.x;
                            p.pos.y -= origin.y;
                            return p;
                        };
                        for (unsigned i = 0; i + 2 < cmd.ElemCount; i += 3)
                        {
                            auto a = vertex(i), b = vertex(i + 1), c = vertex(i + 2);
                            if (i + 5 < cmd.ElemCount && index[i] == index[i + 3] && index[i + 2] == index[i + 4])
                            {
                                auto d = vertex(i + 5);
                                if (a.col == b.col && a.col == c.col && a.col == d.col && a.pos.x < c.pos.x && a.pos.y < c.pos.y &&
                                    a.pos.y == b.pos.y && b.pos.x == c.pos.x && c.pos.y == d.pos.y && d.pos.x == a.pos.x &&
                                    a.uv.y == b.uv.y && b.uv.x == c.uv.x && c.uv.y == d.uv.y && d.uv.x == a.uv.x)
                                {
                                    Rectangle<Pixel>(a, c);
                                    i += 3;
                                    continue;
                                }
                            }
                            Triangle<Pixel>(a, b, c);
                        }
                    }
            }
        };
    };
}
#ifdef _MSC_VER
#pragma optimize("", on)
#pragma runtime_checks("", restore)
#endif
#endif
