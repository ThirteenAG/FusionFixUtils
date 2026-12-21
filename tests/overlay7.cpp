#ifndef NOMINMAX
#define NOMINMAX
#endif
#include "../overlay/OverlayD3D7.hpp"
#include "check.h"
#include "overlaypicture_ddraw.h"
#pragma comment(lib, "ddraw.lib")
#pragma comment(lib, "dxguid.lib")

static void TestDirect3D7(bool pictures)
{
    using Microsoft::WRL::ComPtr;
    DWORD width = pictures ? 1280 : 800, height = pictures ? 720 : 600;
    HWND hwnd = CreateWindowW(L"STATIC", L"", WS_POPUP, 0, 0, int(width), int(height), nullptr, nullptr, nullptr, nullptr);
    ComPtr<IDirectDraw7> dd;
    ComPtr<IDirect3D7> d3d;
    ComPtr<IDirectDrawSurface7> target;
    ComPtr<IDirect3DDevice7> device;
    DDSURFACEDESC2 desc{};
    desc.dwSize = sizeof(desc);
    desc.dwFlags = DDSD_CAPS | DDSD_WIDTH | DDSD_HEIGHT;
    desc.dwWidth = width;
    desc.dwHeight = height;
    desc.ddsCaps.dwCaps = DDSCAPS_OFFSCREENPLAIN | DDSCAPS_3DDEVICE;
    if (FAILED(DirectDrawCreateEx(nullptr, reinterpret_cast<void**>(dd.GetAddressOf()), IID_IDirectDraw7, nullptr)) ||
        FAILED(dd->SetCooperativeLevel(hwnd, DDSCL_NORMAL)) || FAILED(dd->QueryInterface(IID_IDirect3D7, reinterpret_cast<void**>(d3d.GetAddressOf()))) ||
        FAILED(dd->CreateSurface(&desc, &target, nullptr)) ||
        (FAILED(d3d->CreateDevice(IID_IDirect3DHALDevice, target.Get(), &device)) &&
         FAILED(d3d->CreateDevice(IID_IDirect3DRGBDevice, target.Get(), &device))))
    {
        std::printf("  no Direct3D 7 device, skipped\n");
        DestroyWindow(hwnd);
        return;
    }
    D3DVIEWPORT7 view{ 0, 0, width, height, 0, 1 };
    REQUIRE(SUCCEEDED(device->SetViewport(&view)));
    asi_overlay::D3D7Overlay overlay;
    overlay_picture::DirectDrawFrames(overlay, device.Get(), target.Get(), hwnd, width, height, "d3d7", pictures);
    overlay.ShutdownRenderer();
    DestroyWindow(hwnd);
}

TEST_CASE("overlay: Direct3D 7 scene and state")
{
    TestDirect3D7(false);
}

void overlay_picture::Direct3D7()
{
    TestDirect3D7(true);
}
