#ifndef NOMINMAX
#define NOMINMAX
#endif
#include "../overlay/OverlayD3D6.hpp"
#include "check.h"
#include "overlaypicture_ddraw.h"
#pragma comment(lib, "ddraw.lib")
#pragma comment(lib, "dxguid.lib")

static void TestDirect3D6(bool pictures)
{
    using Microsoft::WRL::ComPtr;
    DWORD width = pictures ? 1280 : 800, height = pictures ? 720 : 600;
    HWND hwnd = CreateWindowW(L"STATIC", L"", WS_POPUP, 0, 0, int(width), int(height), nullptr, nullptr, nullptr, nullptr);
    ComPtr<IDirectDraw> base;
    ComPtr<IDirectDraw4> dd;
    ComPtr<IDirect3D3> d3d;
    ComPtr<IDirectDrawSurface4> target;
    ComPtr<IDirect3DDevice3> device;
    DDSURFACEDESC2 desc{};
    desc.dwSize = sizeof(desc);
    desc.dwFlags = DDSD_CAPS | DDSD_WIDTH | DDSD_HEIGHT;
    desc.dwWidth = width;
    desc.dwHeight = height;
    desc.ddsCaps.dwCaps = DDSCAPS_OFFSCREENPLAIN | DDSCAPS_3DDEVICE;
    if (FAILED(DirectDrawCreate(nullptr, &base, nullptr)) || FAILED(base->QueryInterface(IID_IDirectDraw4, reinterpret_cast<void**>(dd.GetAddressOf()))) ||
        FAILED(dd->SetCooperativeLevel(hwnd, DDSCL_NORMAL)) || FAILED(dd->QueryInterface(IID_IDirect3D3, reinterpret_cast<void**>(d3d.GetAddressOf()))) ||
        FAILED(dd->CreateSurface(&desc, &target, nullptr)) ||
        (FAILED(d3d->CreateDevice(IID_IDirect3DHALDevice, target.Get(), &device, nullptr)) &&
         FAILED(d3d->CreateDevice(IID_IDirect3DRGBDevice, target.Get(), &device, nullptr))))
    {
        std::printf("  no Direct3D 6 device, skipped\n");
        DestroyWindow(hwnd);
        return;
    }
    ComPtr<IDirect3DViewport3> viewport;
    REQUIRE(SUCCEEDED(d3d->CreateViewport(&viewport, nullptr)));
    REQUIRE(SUCCEEDED(device->AddViewport(viewport.Get())));
    D3DVIEWPORT2 view{ sizeof(view), 0, 0, width, height, -1, 1, 2, 2, 0, 1 };
    REQUIRE(SUCCEEDED(viewport->SetViewport2(&view)));
    REQUIRE(SUCCEEDED(device->SetCurrentViewport(viewport.Get())));
    asi_overlay::D3D6Overlay overlay;
    overlay_picture::DirectDrawFrames(overlay, device.Get(), target.Get(), hwnd, width, height, "d3d6", pictures);
    overlay.ShutdownRenderer();
    device->DeleteViewport(viewport.Get());
    DestroyWindow(hwnd);
}


TEST_CASE("overlay: Direct3D 6 scene and state")
{
    TestDirect3D6(false);
}

void overlay_picture::Direct3D6()
{
    TestDirect3D6(true);
}
