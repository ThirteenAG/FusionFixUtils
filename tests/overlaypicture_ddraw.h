#pragma once
#include "overlaypicture.h"
#include "check.h"

namespace overlay_picture
{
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
