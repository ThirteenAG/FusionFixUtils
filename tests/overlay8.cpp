// overlay/OverlayD3D8.hpp: closed it leaves the back buffer alone, open it draws, clipped like the other renderers, gives
// the game its device state back and survives resets and another device. 32-bit only: Windows has no 64-bit d3d8.dll.
#ifndef _WIN64
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include "../overlay/OverlayD3D8.hpp"
#include "check.h"
#include "overlaypicture.h"
#include <wrl/client.h>

using Microsoft::WRL::ComPtr;

namespace
{
    struct Renderer
    {
        HWND window = CreateWindowW(L"STATIC", L"", WS_POPUP, 0, 0, 1280, 720, nullptr, nullptr, nullptr, nullptr);
        ComPtr<IDirect3D8> d3d;
        ComPtr<IDirect3DDevice8> device;
        D3DPRESENT_PARAMETERS parameters{};

        bool Start()
        {
            auto create = reinterpret_cast<IDirect3D8*(WINAPI*)(UINT)>(GetProcAddress(LoadLibraryW(L"d3d8.dll"), "Direct3DCreate8"));
            if (!create) return false;
            d3d.Attach(create(D3D_SDK_VERSION));
            return d3d && NewDevice();
        }
        bool NewDevice()
        {
            device.Reset();
            D3DDISPLAYMODE mode{};
            d3d->GetAdapterDisplayMode(D3DADAPTER_DEFAULT, &mode);
            parameters = { 1280, 720, mode.Format, 1, D3DMULTISAMPLE_NONE, D3DSWAPEFFECT_DISCARD, window, TRUE, TRUE, D3DFMT_D16, D3DPRESENTFLAG_LOCKABLE_BACKBUFFER };
            return SUCCEEDED(d3d->CreateDevice(D3DADAPTER_DEFAULT, D3DDEVTYPE_HAL, window, D3DCREATE_SOFTWARE_VERTEXPROCESSING, &parameters, &device));
        }
        // Pixels that aren't black after the overlay's Present
        size_t Frame(asi_overlay::D3D8Overlay& overlay, const RECT* source = nullptr, size_t* outside = nullptr)
        {
            device->Clear(0, nullptr, D3DCLEAR_TARGET, 0, 1.0f, 0);
            overlay.Present(device.Get(), GetModuleHandleW(nullptr), source);
            size_t drawn = 0;
            ComPtr<IDirect3DSurface8> target;
            D3DLOCKED_RECT locked{};
            if (SUCCEEDED(device->GetBackBuffer(0, D3DBACKBUFFER_TYPE_MONO, &target)) && SUCCEEDED(target->LockRect(&locked, nullptr, D3DLOCK_READONLY)))
            {
                for (UINT y = 0; y < parameters.BackBufferHeight; ++y)
                    for (UINT x = 0; x < parameters.BackBufferWidth; ++x)
                        if (reinterpret_cast<const uint32_t*>(static_cast<const BYTE*>(locked.pBits) + y * locked.Pitch)[x] & 0xFFFFFF)
                        {
                            ++drawn;
                            if (outside && !PtInRect(source, { LONG(x), LONG(y) })) ++*outside;
                        }
                target->UnlockRect();
            }
            device->Present(nullptr, nullptr, nullptr, nullptr);
            return drawn;
        }
    };

    ULONG References(IUnknown* object)
    {
        object->AddRef();
        return object->Release();
    }
}

TEST_CASE("overlay: D3D8 frames, device state, reset and another device")
{
    Renderer renderer;
    if (!renderer.Start())
    {
        std::printf("  no Direct3D 8 device here, skipped\n");
        DestroyWindow(renderer.window);
        return;
    }
    asi_overlay::D3D8Overlay overlay;
    CHECK(renderer.Frame(overlay) == 0);
    REQUIRE(overlay.context);
    overlay.SetOpen(true);
    for (int i = 0; i < 8; ++i) renderer.Frame(overlay);
    CHECK(renderer.Frame(overlay) > 10000);

    // Only the part of the back buffer that the game shows
    RECT source{ 100, 50, 900, 500 };
    size_t outside = 0;
    CHECK(renderer.Frame(overlay, &source, &outside) > 10000);
    CHECK(outside == 0);

    // The game's state comes back, a target of its own included
    auto device = renderer.device.Get();
    ComPtr<IDirect3DTexture8> texture, targetTexture;
    ComPtr<IDirect3DVertexBuffer8> stream;
    ComPtr<IDirect3DIndexBuffer8> indices;
    ComPtr<IDirect3DSurface8> target;
    REQUIRE(SUCCEEDED(device->CreateTexture(64, 64, 1, 0, D3DFMT_A8R8G8B8, D3DPOOL_MANAGED, &texture)));
    REQUIRE(SUCCEEDED(device->CreateTexture(256, 256, 1, D3DUSAGE_RENDERTARGET, renderer.parameters.BackBufferFormat, D3DPOOL_DEFAULT, &targetTexture)));
    REQUIRE(SUCCEEDED(targetTexture->GetSurfaceLevel(0, &target)));
    REQUIRE(SUCCEEDED(device->CreateVertexBuffer(1200, 0, D3DFVF_XYZ, D3DPOOL_MANAGED, &stream)));
    REQUIRE(SUCCEEDED(device->CreateIndexBuffer(600, 0, D3DFMT_INDEX16, D3DPOOL_MANAGED, &indices)));
    device->SetRenderTarget(target.Get(), nullptr);
    D3DVIEWPORT8 viewport{ 10, 20, 100, 50, 0.25f, 0.75f }, viewportAfter{};
    device->SetViewport(&viewport);
    D3DMATRIX projection{}, projectionAfter{};
    projection._11 = 3.0f; projection._22 = 4.0f; projection._33 = 1.0f; projection._34 = 1.0f; projection._43 = -0.1f;
    device->SetTransform(D3DTS_PROJECTION, &projection);
    device->SetStreamSource(0, stream.Get(), 12);
    device->SetIndices(indices.Get(), 7);
    device->SetTexture(0, texture.Get());
    device->SetTexture(3, texture.Get());
    device->SetVertexShader(D3DFVF_XYZ);
    device->SetRenderState(D3DRS_FOGENABLE, TRUE);
    device->SetTextureStageState(0, D3DTSS_COLOROP, D3DTOP_ADD);
    auto references = References(texture.Get());
    renderer.device->AddRef();
    auto deviceReferences = renderer.device->Release();
    overlay.Present(device, GetModuleHandleW(nullptr));
    renderer.device->AddRef();
    CHECK(renderer.device->Release() == deviceReferences);
    CHECK(References(texture.Get()) == references);
    ComPtr<IDirect3DSurface8> targetAfter, depthAfter;
    ComPtr<IDirect3DVertexBuffer8> streamAfter;
    ComPtr<IDirect3DIndexBuffer8> indicesAfter;
    ComPtr<IDirect3DBaseTexture8> first, fourth;
    UINT stride = 0, base = 0;
    DWORD shader = 0, fog = 0, operation = 0;
    device->GetRenderTarget(&targetAfter);
    device->GetDepthStencilSurface(&depthAfter);
    device->GetViewport(&viewportAfter);
    device->GetTransform(D3DTS_PROJECTION, &projectionAfter);
    device->GetStreamSource(0, &streamAfter, &stride);
    device->GetIndices(&indicesAfter, &base);
    device->GetTexture(0, &first);
    device->GetTexture(3, &fourth);
    device->GetVertexShader(&shader);
    device->GetRenderState(D3DRS_FOGENABLE, &fog);
    device->GetTextureStageState(0, D3DTSS_COLOROP, &operation);
    CHECK(targetAfter == target);
    CHECK(!depthAfter);
    CHECK(std::memcmp(&viewport, &viewportAfter, sizeof(viewport)) == 0);
    CHECK(std::memcmp(&projection, &projectionAfter, sizeof(projection)) == 0);
    CHECK((streamAfter == stream && stride == 12));
    CHECK((indicesAfter == indices && base == 7));
    CHECK(first.Get() == texture.Get());
    CHECK(fourth.Get() == texture.Get());
    CHECK(shader == D3DFVF_XYZ);
    CHECK(fog == TRUE);
    CHECK(operation == D3DTOP_ADD);

    // A reset fails while anything of the overlay is in the default pool
    device->SetTexture(0, nullptr);
    device->SetTexture(3, nullptr);
    targetAfter.Reset();
    target.Reset();
    targetTexture.Reset();
    ComPtr<IDirect3DSurface8> screen;
    device->GetBackBuffer(0, D3DBACKBUFFER_TYPE_MONO, &screen);
    device->SetRenderTarget(screen.Get(), nullptr);
    screen.Reset();
    overlay.BeforeReset();
    renderer.parameters.BackBufferWidth = 1600;
    renderer.parameters.BackBufferHeight = 900;
    CHECK(SUCCEEDED(device->Reset(&renderer.parameters)));
    renderer.Frame(overlay);
    CHECK(renderer.Frame(overlay) > 10000);
    CHECK(overlay.IsOpen());
    overlay.SetOpen(false);
    CHECK(renderer.Frame(overlay) == 0);

    overlay.ShutdownRenderer();
    CHECK(!overlay.context);
    stream.Reset(); indices.Reset(); streamAfter.Reset(); indicesAfter.Reset(); first.Reset(); fourth.Reset(); texture.Reset();
    REQUIRE(renderer.NewDevice());
    CHECK(renderer.Frame(overlay) == 0);
    overlay.SetOpen(true);
    renderer.Frame(overlay);
    CHECK(renderer.Frame(overlay) > 10000);
    overlay.ShutdownRenderer();
    DestroyWindow(renderer.window);
}

void overlay_picture::Direct3D8()
{
    Renderer renderer;
    if (!renderer.Start())
    {
        std::printf("  no Direct3D 8 device, skipped\n");
        DestroyWindow(renderer.window);
        return;
    }
    asi_overlay::D3D8Overlay overlay;
    auto d = renderer.device.Get();
    auto frame = [&]
    {
        ComPtr<IDirect3DSurface8> target, after;
        REQUIRE(SUCCEEDED(d->GetBackBuffer(0, D3DBACKBUFFER_TYPE_MONO, &target)));
        D3DRECT right{ Width / 2, 0, Width, Height };
        d->Clear(0, nullptr, D3DCLEAR_TARGET, 0xc80000, 1, 0);
        d->Clear(1, &right, D3DCLEAR_TARGET, 0xc800, 1, 0);
        d->SetRenderState(D3DRS_FOGENABLE, TRUE);
        d->SetTextureStageState(0, D3DTSS_COLOROP, D3DTOP_ADD);
        overlay.Present(d, GetModuleHandleW(nullptr));
        DWORD fog{}, op{};
        CHECK(SUCCEEDED(d->GetRenderTarget(&after)) && after == target);
        CHECK(SUCCEEDED(d->GetRenderState(D3DRS_FOGENABLE, &fog)) && fog);
        CHECK(SUCCEEDED(d->GetTextureStageState(0, D3DTSS_COLOROP, &op)) && op == D3DTOP_ADD);
        D3DLOCKED_RECT lock{};
        REQUIRE(SUCCEEDED(target->LockRect(&lock, nullptr, D3DLOCK_READONLY)));
        Image image(Width * Height);
        for (int y = 0; y < Height; ++y) memcpy(&image[y * Width], static_cast<BYTE*>(lock.pBits) + y * lock.Pitch, Width * 4);
        target->UnlockRect();
        return image;
    };
    Check(overlay, "d3d8", frame);
    overlay.framed = true;
    frame();
    overlay.BeforeReset();
    REQUIRE(SUCCEEDED(d->Reset(&renderer.parameters)));
    frame();
    REQUIRE(overlay.picture != ImTextureID_Invalid);
    overlay.BeforeReset();
    renderer.parameters.Flags = 0;
    renderer.parameters.MultiSampleType = D3DMULTISAMPLE_4_SAMPLES;
    if (SUCCEEDED(d->Reset(&renderer.parameters)))
    {
        d->Clear(0, nullptr, D3DCLEAR_TARGET, 0xc80000, 1, 0);
        overlay.Present(d, GetModuleHandleW(nullptr));
        REQUIRE(overlay.picture != ImTextureID_Invalid);
        auto copy = reinterpret_cast<IDirect3DTexture8*>(uintptr_t(overlay.picture));
        D3DLOCKED_RECT lock{};
        REQUIRE(SUCCEEDED(copy->LockRect(0, &lock, nullptr, D3DLOCK_READONLY)));
        CHECK((*static_cast<DWORD*>(lock.pBits) & 0xffffff) == 0xc80000);
        copy->UnlockRect(0);
    }
    else std::printf("  no Direct3D 8 multisampled back buffer, skipped\n");
    overlay.SetOpen(false);
    overlay.Present(d, GetModuleHandleW(nullptr));
    CHECK(overlay.picture == ImTextureID_Invalid);
    overlay.ShutdownRenderer();
    DestroyWindow(renderer.window);
}
#endif
