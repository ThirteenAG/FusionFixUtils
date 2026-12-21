#pragma once
#ifdef ASI_OVERLAY
#include <ddraw.h>
#include <d3d.h>
#include <wrl/client.h>
#include <algorithm>
#include <bit>

namespace asi_overlay
{
    template<class Surface>
    struct DirectDrawPicture
    {
        Microsoft::WRL::ComPtr<Surface> surface;
        DWORD width{}, height{}, flags{}, aspect{}, minWidth{}, minHeight{};

        bool convert = false;

        // Some DirectDraw drivers cannot stretch a 16-bit target into an X8R8G8B8 texture.
        bool Convert(Surface* source, const DDSURFACEDESC2& from)
        {
            const auto& format = from.ddpfPixelFormat;
            const bool rgb565 = format.dwRBitMask == 0xf800 && format.dwGBitMask == 0x7e0;
            const bool rgb555 = format.dwRBitMask == 0x7c00 && format.dwGBitMask == 0x3e0;
            if (format.dwRGBBitCount != 16 || format.dwBBitMask != 31 || !(rgb565 || rgb555))
                return false;

            DDSURFACEDESC2 input{ sizeof(input) }, output{ sizeof(output) };
            if (FAILED(source->Lock(nullptr, &input, DDLOCK_WAIT | DDLOCK_READONLY, nullptr)))
                return false;
            if (FAILED(surface->Lock(nullptr, &output, DDLOCK_WAIT | DDLOCK_WRITEONLY, nullptr)))
            {
                source->Unlock(nullptr);
                return false;
            }
            for (DWORD y = 0; y < height; ++y)
            {
                auto src = reinterpret_cast<const WORD*>(static_cast<const BYTE*>(input.lpSurface) +
                    LONG(y * from.dwHeight / height) * input.lPitch);
                auto dst = reinterpret_cast<DWORD*>(static_cast<BYTE*>(output.lpSurface) + LONG(y) * output.lPitch);
                for (DWORD x = 0; x < width; ++x)
                {
                    const DWORD pixel = src[x * from.dwWidth / width];
                    const DWORD r = (pixel >> (rgb565 ? 11 : 10)) & 31;
                    const DWORD g = (pixel >> 5) & (rgb565 ? 63 : 31);
                    const DWORD b = pixel & 31;
                    const DWORD rb = (r << 16) | b;
                    dst[x] = 0xff000000 | (rb << 3) | ((rb >> 2) & 0x070007) |
                        ((rgb565 ? (g << 2) | (g >> 4) : (g << 3) | (g >> 2)) << 8);
                }
            }
            auto result = surface->Unlock(nullptr);
            return SUCCEEDED(source->Unlock(nullptr)) && SUCCEEDED(result);
        }

        template<class Caps>
        void Limits(const Caps& caps)
        {
            flags = caps.dpcTriCaps.dwTextureCaps;
            aspect = caps.dwMaxTextureAspectRatio;
            minWidth = caps.dwMinTextureWidth;
            minHeight = caps.dwMinTextureHeight;
        }

        template<class Draw>
        bool Copy(Draw* draw, Surface* source, const DDSURFACEDESC2& from, DWORD maxWidth, DWORD maxHeight)
        {
            DWORD w = std::min(maxWidth, std::max(1ul, from.dwWidth / 2));
            DWORD h = std::min(maxHeight, std::max(1ul, from.dwHeight / 2));
            if (flags & D3DPTEXTURECAPS_SQUAREONLY) w = h = std::min(w, h);
            if (flags & D3DPTEXTURECAPS_POW2)
            {
                w = std::bit_floor(w);
                h = std::bit_floor(h);
            }
            if (aspect)
            {
                if (w > h * aspect) w = h * aspect;
                if (h > w * aspect) h = w * aspect;
                if (flags & D3DPTEXTURECAPS_POW2)
                {
                    w = std::bit_floor(w);
                    h = std::bit_floor(h);
                }
            }
            if (!w || !h || w < minWidth || h < minHeight) return false;
            if (!surface || w != width || h != height || surface->IsLost() != DD_OK)
            {
                surface.Reset();
                convert = false;
                DDSURFACEDESC2 desc{};
                desc.dwSize = sizeof(desc);
                desc.dwFlags = DDSD_CAPS | DDSD_WIDTH | DDSD_HEIGHT | DDSD_PIXELFORMAT;
                desc.dwWidth = width = w;
                desc.dwHeight = height = h;
                desc.ddpfPixelFormat = { sizeof(DDPIXELFORMAT), DDPF_RGB, 0, 32, 0xff0000, 0xff00, 0xff, 0 };
                desc.ddsCaps.dwCaps = DDSCAPS_TEXTURE;
                desc.ddsCaps.dwCaps2 = DDSCAPS2_TEXTUREMANAGE;
                if (FAILED(draw->CreateSurface(&desc, &surface, nullptr)))
                {
                    desc.ddsCaps.dwCaps2 = 0;
                    desc.ddsCaps.dwCaps |= DDSCAPS_SYSTEMMEMORY;
                    if (FAILED(draw->CreateSurface(&desc, &surface, nullptr))) return false;
                }
            }
            if (!convert || from.ddpfPixelFormat.dwRGBBitCount != 16)
            {
                const auto result = surface->Blt(nullptr, source, nullptr, DDBLT_WAIT, nullptr);
                if (SUCCEEDED(result))
                    return true;
                if (result == DDERR_SURFACELOST || from.ddpfPixelFormat.dwRGBBitCount != 16)
                    return false;
                convert = true;
            }
            return Convert(source, from);
        }
    };
}
#endif
