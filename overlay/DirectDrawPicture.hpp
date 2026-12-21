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
            return SUCCEEDED(surface->Blt(nullptr, source, nullptr, DDBLT_WAIT, nullptr));
        }
    };
}
#endif
