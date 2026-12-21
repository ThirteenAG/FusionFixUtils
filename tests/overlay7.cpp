#ifndef NOMINMAX
#define NOMINMAX
#endif
#include "../overlay/OverlayD3D7.hpp"
#include "check.h"
#pragma comment(lib, "ddraw.lib")
#pragma comment(lib, "dxguid.lib")

TEST_CASE("overlay: Direct3D 7 scene and state")
{
    using Microsoft::WRL::ComPtr;
    HWND hwnd = CreateWindowW(L"STATIC", L"", WS_POPUP, 0, 0, 800, 600, nullptr, nullptr, nullptr, nullptr);
    ComPtr<IDirectDraw7> dd;
    ComPtr<IDirect3D7> d3d;
    ComPtr<IDirectDrawSurface7> target;
    ComPtr<IDirect3DDevice7> device;
    DDSURFACEDESC2 desc{};
    desc.dwSize = sizeof(desc);
    desc.dwFlags = DDSD_CAPS | DDSD_WIDTH | DDSD_HEIGHT;
    desc.dwWidth = 800;
    desc.dwHeight = 600;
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
    D3DVIEWPORT7 view{ 0, 0, 800, 600, 0, 1 };
    REQUIRE(SUCCEEDED(device->SetViewport(&view)));
    asi_overlay::D3D7Overlay overlay;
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
    DestroyWindow(hwnd);
}
