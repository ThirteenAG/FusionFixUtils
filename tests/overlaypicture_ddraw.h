#pragma once
#include "overlaypicture.h"
#include "check.h"

namespace overlay_picture
{
    template<class Draw, class Surface>
    void DirectDrawCopy(Draw* draw, DWORD bits)
    {
        using Microsoft::WRL::ComPtr;
        DDSURFACEDESC2 desc{ sizeof(desc) };
        desc.dwFlags = DDSD_CAPS | DDSD_WIDTH | DDSD_HEIGHT | DDSD_PIXELFORMAT;
        desc.dwWidth = 128;
        desc.dwHeight = 64;
        desc.ddsCaps.dwCaps = DDSCAPS_OFFSCREENPLAIN | DDSCAPS_SYSTEMMEMORY;
        desc.ddpfPixelFormat = { sizeof(DDPIXELFORMAT), DDPF_RGB, 0, bits,
            bits == 32 ? 0xff0000ul : 0xf800ul, bits == 32 ? 0xff00ul : 0x07e0ul, bits == 32 ? 0xfful : 0x001ful, 0 };
        ComPtr<Surface> source;
        REQUIRE(SUCCEEDED(draw->CreateSurface(&desc, &source, nullptr)));
        DDBLTFX fill{ sizeof(fill) };
        fill.dwFillColor = desc.ddpfPixelFormat.dwRBitMask;
        REQUIRE(SUCCEEDED(source->Blt(nullptr, nullptr, nullptr, DDBLT_COLORFILL | DDBLT_WAIT, &fill)));
        RECT bottom{ 0, 32, 128, 64 };
        fill.dwFillColor = desc.ddpfPixelFormat.dwGBitMask | desc.ddpfPixelFormat.dwBBitMask;
        REQUIRE(SUCCEEDED(source->Blt(&bottom, nullptr, nullptr, DDBLT_COLORFILL | DDBLT_WAIT, &fill)));

        asi_overlay::DirectDrawPicture<Surface> copy;
        REQUIRE(copy.Copy(draw, source.Get(), desc, 256, 256));
        CHECK(copy.width == 64 && copy.height == 32);
        auto verify = [&]
        {
            DDSURFACEDESC2 lock{ sizeof(lock) };
            REQUIRE(SUCCEEDED(copy.surface->Lock(nullptr, &lock, DDLOCK_WAIT | DDLOCK_READONLY, nullptr)));
            const auto first = static_cast<DWORD*>(lock.lpSurface)[0];
            const auto last = reinterpret_cast<DWORD*>(static_cast<BYTE*>(lock.lpSurface) + 31 * lock.lPitch)[63];
            CHECK(SUCCEEDED(copy.surface->Unlock(nullptr)));
            CHECK((first & 0xffffff) == 0xff0000);
            CHECK((last & 0xffffff) == 0xffff);
        };
        verify();
        if (bits == 16)
        {
            // Exercise the conversion even on drivers that handle the blit themselves.
            copy.convert = true;
            REQUIRE(copy.Copy(draw, source.Get(), desc, 256, 256));
            verify();
        }
    }

    template<class Overlay, class Device, class Surface>
    void DirectDrawFrames(Overlay& overlay, Device* device, Surface* target, HWND hwnd, DWORD width, DWORD height,
        const char* name, bool pictures)
    {
        auto module = GetModuleHandleW(nullptr);
        auto frame = [&]
        {
            if (pictures)
            {
                DDBLTFX fill{ sizeof(fill) };
                fill.dwFillColor = 0xc80000;
                REQUIRE(SUCCEEDED(target->Blt(nullptr, nullptr, nullptr, DDBLT_COLORFILL | DDBLT_WAIT, &fill)));
                RECT right{ LONG(width / 2), 0, LONG(width), LONG(height) };
                fill.dwFillColor = 0xc800;
                REQUIRE(SUCCEEDED(target->Blt(&right, nullptr, nullptr, DDBLT_COLORFILL | DDBLT_WAIT, &fill)));
            }
            device->SetRenderState(D3DRENDERSTATE_FOGENABLE, TRUE);
            REQUIRE(SUCCEEDED(device->BeginScene()));
            bool drawn = overlay.Present(hwnd, module, device);
            CHECK(SUCCEEDED(device->EndScene()));
            CHECK(drawn == overlay.IsOpen());
            DWORD fog = 0;
            CHECK(SUCCEEDED(device->GetRenderState(D3DRENDERSTATE_FOGENABLE, &fog)) && fog);
            overlay_picture::Image image;
            if (pictures)
            {
                DDSURFACEDESC2 lock{ sizeof(lock) };
                REQUIRE(SUCCEEDED(target->Lock(nullptr, &lock, DDLOCK_WAIT | DDLOCK_READONLY, nullptr)));
                REQUIRE(lock.ddpfPixelFormat.dwRGBBitCount == 32);
                image.resize(width * height);
                for (DWORD y = 0; y < height; ++y)
                    memcpy(&image[y * width], static_cast<BYTE*>(lock.lpSurface) + y * lock.lPitch, width * 4);
                target->Unlock(nullptr);
            }
            return image;
        };
        if (pictures)
        {
            using Draw = std::conditional_t<std::is_same_v<Surface, IDirectDrawSurface7>, IDirectDraw7, IDirectDraw4>;
            Microsoft::WRL::ComPtr<IUnknown> owner;
            Microsoft::WRL::ComPtr<Draw> draw;
            REQUIRE(SUCCEEDED(target->GetDDInterface(reinterpret_cast<void**>(owner.GetAddressOf()))));
            const auto& iid = std::is_same_v<Draw, IDirectDraw7> ? IID_IDirectDraw7 : IID_IDirectDraw4;
            REQUIRE(SUCCEEDED(owner->QueryInterface(iid, reinterpret_cast<void**>(draw.GetAddressOf()))));
            DirectDrawCopy<Draw, Surface>(draw.Get(), 16);
            DirectDrawCopy<Draw, Surface>(draw.Get(), 32);
            overlay_picture::Check(overlay, name, frame);
            overlay.framed = true;
            frame();
            overlay.BeforeReset();
            CHECK(overlay.picture == ImTextureID_Invalid);
            frame();
            CHECK(overlay.picture != ImTextureID_Invalid);
            overlay.SetOpen(false);
            frame();
            CHECK(overlay.picture == ImTextureID_Invalid);
        }
        else
        {
            overlay.Present(hwnd, module, device);
            overlay.SetOpen(true);
            frame();
        }
    }
}
