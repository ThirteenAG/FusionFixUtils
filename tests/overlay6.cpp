#ifndef NOMINMAX
#define NOMINMAX
#endif
#include "../overlay/OverlayD3D6.hpp"
#include "check.h"
#pragma comment(lib, "ddraw.lib")
#pragma comment(lib, "dxguid.lib")

TEST_CASE("overlay: Direct3D 6 scene and state")
{
    using Microsoft::WRL::ComPtr;
    HWND hwnd = CreateWindowW(L"STATIC", L"", WS_POPUP, 0, 0, 800, 600, nullptr, nullptr, nullptr, nullptr);
    ComPtr<IDirectDraw> base;
    ComPtr<IDirectDraw4> dd;
    ComPtr<IDirect3D3> d3d;
    ComPtr<IDirectDrawSurface4> target;
    ComPtr<IDirect3DDevice3> device;
    DDSURFACEDESC2 desc{};
    desc.dwSize = sizeof(desc);
    desc.dwFlags = DDSD_CAPS | DDSD_WIDTH | DDSD_HEIGHT;
    desc.dwWidth = 800;
    desc.dwHeight = 600;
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
    D3DVIEWPORT2 view{ sizeof(view), 0, 0, 800, 600, -1, 1, 2, 2, 0, 1 };
    REQUIRE(SUCCEEDED(viewport->SetViewport2(&view)));
    REQUIRE(SUCCEEDED(device->SetCurrentViewport(viewport.Get())));
    asi_overlay::D3D6Overlay overlay;
    auto module = GetModuleHandleW(nullptr);
    overlay.Present(hwnd, module, device.Get());
    overlay.SetOpen(true);
    device->SetRenderState(D3DRENDERSTATE_FOGENABLE, TRUE);
    REQUIRE(SUCCEEDED(device->BeginScene()));
    CHECK(overlay.Present(hwnd, module, device.Get()));
    CHECK(SUCCEEDED(device->EndScene()));
    DWORD fog = 0;
    CHECK(SUCCEEDED(device->GetRenderState(D3DRENDERSTATE_FOGENABLE, &fog)) && fog);
    overlay.ShutdownRenderer();
    device->DeleteViewport(viewport.Get());
    DestroyWindow(hwnd);
}

