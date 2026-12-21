#ifndef NOMINMAX
#define NOMINMAX
#endif
#include "../overlay/OverlayD3D9.hpp"
#include "../overlay/OverlaySoftware.hpp"
#include "../overlay/Debug.hpp"
#include "check.h"
#include <wrl/client.h>
#include <chrono>

TEST_CASE("overlay: overhead camera moves on the map without turning")
{
    using Camera = asi_debug::FreeCamera;
    asi_debug::Vector eye{}, forward{ 0, 1, 0 }, up{ 0, 0, 1 };
    CHECK(!Camera::overhead);
    Camera::overhead = true;
    Camera::Update(0, eye, forward, up);
    Camera::Set(true);
    Camera::AddMouse(100, 100);
    for (auto key : { 'W', 'E', 'D' }) Camera::Message(WM_KEYDOWN, key, 0);
    CHECK(Camera::Update(0.1f, eye, forward, up));
    for (auto key : { 'W', 'E', 'D' }) Camera::Message(WM_KEYUP, key, 0);
    CHECK(eye.x > 0 && eye.y > 0 && eye.z > 0);
    CHECK(forward.x == 0 && forward.y == 1 && forward.z == 0);
    Camera::Set(false);
    Camera::overhead = false;
}

TEST_CASE("overlay: software page compared with Direct3D 9")
{
    using Microsoft::WRL::ComPtr;
    constexpr int width = 1920, height = 1080;
    HWND window = CreateWindowW(L"STATIC", L"", WS_POPUP, 0, 0, width, height, nullptr, nullptr, nullptr, nullptr);
    auto module = GetModuleHandleW(nullptr);
    std::vector<unsigned> pixels(width * height);
    asi_overlay::SoftwareOverlay cpu;
    auto frame = [&] { cpu.Present(window, module, pixels.data(), width * 4, width, height, 0xff0000, 0xff00, 255); };
    frame();
    CHECK(std::count(pixels.begin(), pixels.end(), 0u) == width * height);
    cpu.SetOpen(true);
    for (int i = 0; i < 5; ++i) frame();
    auto start = std::chrono::steady_clock::now();
    for (int i = 0; i < 20; ++i) frame();
    std::printf("  software 1080p %.2f ms/frame\n", std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count() / 20);
    std::fill(pixels.begin(), pixels.end(), 0);
    frame();
    CHECK(std::count(pixels.begin(), pixels.end(), 0u) < width * height - 10000);
    cpu.ShutdownRenderer();

    ComPtr<IDirect3D9> api;
    api.Attach(Direct3DCreate9(D3D_SDK_VERSION));
    ComPtr<IDirect3DDevice9> device;
    D3DPRESENT_PARAMETERS params{};
    params.Windowed = TRUE;
    params.hDeviceWindow = window;
    params.BackBufferWidth = width;
    params.BackBufferHeight = height;
    params.BackBufferFormat = D3DFMT_X8R8G8B8;
    params.SwapEffect = D3DSWAPEFFECT_DISCARD;
    params.Flags = D3DPRESENTFLAG_LOCKABLE_BACKBUFFER;
    if (api && SUCCEEDED(api->CreateDevice(0, D3DDEVTYPE_HAL, window, D3DCREATE_SOFTWARE_VERTEXPROCESSING, &params, &device)))
    {
        asi_overlay::D3D9Overlay gpu;
        gpu.Present(device.Get(), module);
        gpu.SetOpen(true);
        for (int i = 0; i < 26; ++i)
        {
            device->Clear(0, nullptr, D3DCLEAR_TARGET, 0, 1, 0);
            gpu.Present(device.Get(), module);
        }
        ComPtr<IDirect3DSurface9> surface;
        REQUIRE(SUCCEEDED(device->GetBackBuffer(0, 0, D3DBACKBUFFER_TYPE_MONO, &surface)));
        D3DLOCKED_RECT lock{};
        REQUIRE(SUCCEEDED(surface->LockRect(&lock, nullptr, D3DLOCK_READONLY)));
        int different = 0, drawn = 0;
        for (int y = 0; y < height; ++y)
        {
            auto row = reinterpret_cast<unsigned*>(static_cast<BYTE*>(lock.pBits) + y * lock.Pitch);
            for (int x = 0; x < width; ++x)
            {
                if (row[x] & 0xffffff) ++drawn;
                for (int s = 0; s < 24; s += 8)
                    if (abs(int((row[x] >> s) & 255) - int((pixels[y * width + x] >> s) & 255)) > 8)
                    {
                        ++different;
                        break;
                    }
            }
        }
        surface->UnlockRect();
        std::printf("  %d different pixels, %d drawn\n", different, drawn);
        CHECK(drawn > 10000);
        CHECK(different < drawn / 20);
        gpu.ShutdownRenderer();
    }
    else std::printf("  no D3D9 device, comparison skipped\n");
    DestroyWindow(window);
}

TEST_CASE("overlay: software clipping and bottom-up 565 and 555")
{
    ImTextureData texture;
    texture.Create(ImTextureFormat_RGBA32, 1, 1);
    memset(texture.Pixels, 255, 4);
    texture.SetTexID(ImTextureID(uintptr_t(&texture)));
    ImDrawListSharedData shared;
    ImDrawList list(&shared);
    list.VtxBuffer.resize(4);
    for (int i = 0; i < 4; ++i)
        list.VtxBuffer[i] = { { (i == 1 || i == 2) ? 8.f : 0.f, i >= 2 ? 8.f : 0.f }, {}, IM_COL32(255, 255, 0, 128) };
    for (int i : { 0, 1, 2, 0, 2, 3 }) list.IdxBuffer.push_back(ImDrawIdx(i));
    ImDrawCmd cmd;
    cmd.TexRef = ImTextureRef(texture.TexID);
    cmd.ClipRect = { 1, 2, 6, 5 };
    cmd.ElemCount = 6;
    list.CmdBuffer.push_back(cmd);
    ImDrawData data;
    data.CmdLists.push_back(&list);
    for (unsigned green : { 0x7e0u, 0x3e0u })
    {
        uint16_t pixels[8][10]{};
        asi_overlay::SoftwareOverlay::Draw(&data, pixels[7], -20, 8, 8, green == 0x7e0 ? 0xf800 : 0x7c00, green, 31);
        for (int y = 0; y < 8; ++y)
            for (int x = 0; x < 10; ++x)
                CHECK(pixels[7 - y][x] == ((x >= 1 && x < 6 && y >= 2 && y < 5) ? (green == 0x7e0 ? 0x8400 : 0x4200) : 0));
        list.IdxBuffer[3] = 2;
        list.IdxBuffer[4] = 0;
    }
    texture.SetTexID(ImTextureID_Invalid);
}
