// The game beside the options: the undarkened right side, and its whole picture in a frame.
// ASI_PICTURE_DUMP=<folder> keeps what was drawn as .bmp files.
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include "../overlay/OverlayD3D9.hpp"
#include "../overlay/OverlayD3D11.hpp"
#include "overlaypicture.h"
#include "../overlay/OverlaySoftware.hpp"
#include "check.h"
#include <d3d11_1.h>
#include <wrl/client.h>
#include <functional>
#include <fstream>
#pragma comment(lib, "d3d9.lib")
#pragma comment(lib, "d3d11.lib")

using Microsoft::WRL::ComPtr;
void OpenLikeSupporter(asi_overlay::Overlay& overlay, const std::filesystem::path& file);

using namespace overlay_picture;

namespace overlay_picture
{

    // The "game": red left, green right, with an alpha of zero as many games leave it
    Image Game()
    {
        Image image(Width * Height);
        for (int i = 0; i < Width * Height; ++i) image[i] = i % Width < Width / 2 ? 0x00C80000 : 0x0000C800;
        return image;
    }

    bool Is(uint32_t pixel, uint32_t color)
    {
        for (int s = 0; s < 24; s += 8)
            if (std::abs(int((pixel >> s) & 255) - int((color >> s) & 255)) > 3) return false;
        return true;
    }

    size_t Count(const Image& image, uint32_t color, int left, int right)
    {
        size_t n = 0;
        for (int y = 0; y < Height; ++y)
            for (int x = left; x < right; ++x) n += Is(image[y * Width + x], color);
        return n;
    }

    void Dump(const Image& image, const char* name)
    {
        char folder[MAX_PATH]{};
        if (!GetEnvironmentVariableA("ASI_PICTURE_DUMP", folder, MAX_PATH)) return;
        BITMAPINFOHEADER info{ sizeof(info), Width, -Height, 1, 32 };
        BITMAPFILEHEADER file{ 0x4D42, DWORD(sizeof(file) + sizeof(info) + image.size() * 4), 0, 0, sizeof(file) + sizeof(info) };
        std::ofstream out(std::string(folder) + "/" + name + ".bmp", std::ios::binary);
        out.write(reinterpret_cast<char*>(&file), sizeof(file));
        out.write(reinterpret_cast<char*>(&info), sizeof(info));
        out.write(reinterpret_cast<const char*>(image.data()), image.size() * 4);
    }

    // frame() presents the overlay over the game and returns the result
    void Check(asi_overlay::Overlay& overlay, const std::string& name, const std::function<Image()>& frame)
    {
        frame();
        auto file = std::filesystem::temp_directory_path() / ("FusionFixUtils-" + std::to_string(GetCurrentProcessId()) + "-" + name + ".token");
        overlay.framed = false;
        OpenLikeSupporter(overlay, file);
        std::filesystem::remove(file);
        CHECK(overlay.SupporterStatus() == asi_overlay::supporter::Status::Valid);
        auto page = overlay.AddPage("Debug", "Picture", [](asi_overlay::OverlayUI& ui)
        {
            ui.Section("Section");
            static float x = 1, y = 2, z = 3;
            ui.Coordinates("Place", x, y, z);
            ui.Value("Name", "Shown");
        }, -200);
        overlay.SelectPage(page);
        for (int i = 0; i < 4; ++i) frame();
        auto open = frame();
        Dump(open, (name + "-beside").c_str());
        // The right side shows the game as it is and only there
        CHECK(Count(open, 0xC800, Width * 2 / 3, Width) > size_t(Width * Height / 8));
        CHECK(Count(open, 0xC80000, 0, Width / 2) == 0);
        overlay.framed = true;
        for (int i = 0; i < 2; ++i) frame();
        auto framed = frame();
        Dump(framed, (name + "-framed").c_str());
        // Both halves of the game, the same size, opaque, in the right column
        auto red = Count(framed, 0xC80000, 0, Width), green = Count(framed, 0xC800, 0, Width);
        CHECK(red > size_t(Width * Height / 30));
        CHECK(red < green * 1.1f && green < red * 1.1f);
        CHECK(Count(framed, 0xC80000, 0, Width / 2) == 0);
        overlay.framed = false;
        for (int i = 0; i < 2; ++i) frame();
        CHECK(Count(frame(), 0xC80000, 0, Width) == 0);
        overlay.Remove(page);
    }
}

TEST_CASE("overlay: the game beside the options, Direct3D 9")
{
    HWND window = CreateWindowW(L"STATIC", L"", WS_POPUP, 0, 0, Width, Height, nullptr, nullptr, nullptr, nullptr);
    ComPtr<IDirect3D9> d3d;
    d3d.Attach(Direct3DCreate9(D3D_SDK_VERSION));
    ComPtr<IDirect3DDevice9> device;
    D3DPRESENT_PARAMETERS parameters{ UINT(Width), UINT(Height), D3DFMT_A8R8G8B8, 1, D3DMULTISAMPLE_NONE, 0, D3DSWAPEFFECT_DISCARD, window, TRUE };
    if (!d3d || FAILED(d3d->CreateDevice(D3DADAPTER_DEFAULT, D3DDEVTYPE_HAL, window, D3DCREATE_SOFTWARE_VERTEXPROCESSING, &parameters, &device)))
        std::printf("  no Direct3D 9 device, skipped\n");
    else
    {
        asi_overlay::D3D9Overlay overlay;
        auto frame = [&]
        {
            ComPtr<IDirect3DSurface9> target, read;
            REQUIRE(SUCCEEDED(device->GetBackBuffer(0, 0, D3DBACKBUFFER_TYPE_MONO, &target)));
            D3DRECT right{ Width / 2, 0, Width, Height };
            device->Clear(0, nullptr, D3DCLEAR_TARGET, 0x00C80000, 1, 0);
            device->Clear(1, &right, D3DCLEAR_TARGET, 0x0000C800, 1, 0);
            overlay.Present(device.Get(), GetModuleHandleW(nullptr));
            REQUIRE(SUCCEEDED(device->CreateOffscreenPlainSurface(Width, Height, D3DFMT_A8R8G8B8, D3DPOOL_SYSTEMMEM, &read, nullptr)));
            REQUIRE(SUCCEEDED(device->GetRenderTargetData(target.Get(), read.Get())));
            D3DLOCKED_RECT lock{};
            REQUIRE(SUCCEEDED(read->LockRect(&lock, nullptr, D3DLOCK_READONLY)));
            Image image(Width * Height);
            for (int y = 0; y < Height; ++y) memcpy(&image[y * Width], static_cast<BYTE*>(lock.pBits) + y * lock.Pitch, Width * 4);
            read->UnlockRect();
            return image;
        };
        Check(overlay, "d3d9", frame);
        // The copy doesn't stop a reset
        overlay.framed = true;
        frame();
        overlay.BeforeReset();
        CHECK(SUCCEEDED(device->Reset(&parameters)));
        CHECK(Count(frame(), 0xC80000, Width / 2, Width) > 0);
        overlay.ShutdownRenderer();
        CHECK(SUCCEEDED(device->Reset(&parameters)));
    }
    DestroyWindow(window);
}

TEST_CASE("overlay: the game beside the options, Direct3D 11")
{
    for (UINT samples : { 1u, 4u })
    {
        HWND window = CreateWindowW(L"STATIC", L"", WS_POPUP, 0, 0, Width, Height, nullptr, nullptr, nullptr, nullptr);
        DXGI_SWAP_CHAIN_DESC desc{ { UINT(Width), UINT(Height), {}, DXGI_FORMAT_B8G8R8A8_UNORM }, { samples }, DXGI_USAGE_RENDER_TARGET_OUTPUT, 1, window, TRUE };
        ComPtr<IDXGISwapChain> chain;
        ComPtr<ID3D11Device> device;
        ComPtr<ID3D11DeviceContext> context;
        REQUIRE(SUCCEEDED(D3D11CreateDeviceAndSwapChain(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, D3D11_CREATE_DEVICE_BGRA_SUPPORT, nullptr, 0,
            D3D11_SDK_VERSION, &desc, &chain, &device, nullptr, &context)));
        ComPtr<ID3D11Texture2D> target, game, flat, read;
        REQUIRE(SUCCEEDED(chain->GetBuffer(0, IID_PPV_ARGS(&target))));
        D3D11_TEXTURE2D_DESC texture{};
        target->GetDesc(&texture);
        texture.SampleDesc.Count = 1;
        texture.BindFlags = 0;
        auto source = Game();
        D3D11_SUBRESOURCE_DATA data{ source.data(), Width * 4 };
        REQUIRE(SUCCEEDED(device->CreateTexture2D(&texture, &data, &game)));
        REQUIRE(SUCCEEDED(device->CreateTexture2D(&texture, nullptr, &flat)));
        texture.Usage = D3D11_USAGE_STAGING;
        texture.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
        REQUIRE(SUCCEEDED(device->CreateTexture2D(&texture, nullptr, &read)));
        ComPtr<ID3D11RenderTargetView> view;
        REQUIRE(SUCCEEDED(device->CreateRenderTargetView(target.Get(), nullptr, &view)));
        ComPtr<ID3D11DeviceContext1> context1;
        REQUIRE(SUCCEEDED(context.As(&context1)));
        asi_overlay::D3D11Overlay overlay;
        auto frame = [&]
        {
            if (samples == 1) context->CopyResource(target.Get(), game.Get());
            else
            {
                FLOAT red[]{ 200 / 255.f, 0, 0, 0 }, green[]{ 0, 200 / 255.f, 0, 0 };
                D3D11_RECT left{ 0, 0, Width / 2, Height }, right{ Width / 2, 0, Width, Height };
                context1->ClearView(view.Get(), red, &left, 1);
                context1->ClearView(view.Get(), green, &right, 1);
            }
            overlay.Present(chain.Get(), GetModuleHandleW(nullptr));
            if (samples == 1) context->CopyResource(read.Get(), target.Get());
            else
            {
                context->ResolveSubresource(flat.Get(), 0, target.Get(), 0, DXGI_FORMAT_B8G8R8A8_UNORM);
                context->CopyResource(read.Get(), flat.Get());
            }
            D3D11_MAPPED_SUBRESOURCE map{};
            REQUIRE(SUCCEEDED(context->Map(read.Get(), 0, D3D11_MAP_READ, 0, &map)));
            Image image(Width * Height);
            for (int y = 0; y < Height; ++y) memcpy(&image[y * Width], static_cast<BYTE*>(map.pData) + y * map.RowPitch, Width * 4);
            context->Unmap(read.Get(), 0);
            return image;
        };
        Check(overlay, samples == 1 ? "d3d11" : "d3d11-msaa", frame);
        overlay.ShutdownRenderer();
        DestroyWindow(window);
    }
}

TEST_CASE("overlay: the game beside the options, software")
{
    HWND window = CreateWindowW(L"STATIC", L"", WS_POPUP, 0, 0, Width, Height, nullptr, nullptr, nullptr, nullptr);
    asi_overlay::SoftwareOverlay overlay;
    auto frame = [&]
    {
        auto image = Game();
        overlay.Present(window, GetModuleHandleW(nullptr), image.data() + Width * (Height - 1), -Width * 4,
            Width, Height, 0xff0000, 0xff00, 0xff);
        CHECK(std::none_of(image.begin(), image.end(), [](auto c) { return c >> 24; }));
        for (int y = 0; y < Height / 2; ++y)
            std::swap_ranges(image.begin() + y * Width, image.begin() + (y + 1) * Width, image.begin() + (Height - 1 - y) * Width);
        return image;
    };
    Check(overlay, "software", frame);
    overlay.framed = true;
    frame();
    overlay.BeforeReset();
    CHECK(Count(frame(), 0xC80000, Width / 2, Width) > 0);
    std::vector<uint16_t> rgb565(Width * Height);
    for (int i = 0; i < Width * Height; ++i) rgb565[i] = i % Width < Width / 2 ? 0xf800 : 0x07e0;
    overlay.Present(window, GetModuleHandleW(nullptr), rgb565.data(), Width * 2, Width, Height, 0xf800, 0x7e0, 0x1f);
    CHECK(std::count(rgb565.begin(), rgb565.end(), 0xf800) > Width * Height / 30);
    CHECK(std::count(rgb565.begin(), rgb565.end(), 0x07e0) > Width * Height / 30);
    overlay.SetOpen(false);
    CHECK(frame() == Game());
    CHECK(overlay.picture == ImTextureID_Invalid);
    overlay.ShutdownRenderer();
    DestroyWindow(window);
}

TEST_CASE("overlay: the game beside the options, Direct3D 12")
{
    overlay_picture::Direct3D12();
}

TEST_CASE("overlay: the game beside the options, Direct3D 6")
{
    overlay_picture::Direct3D6();
}

TEST_CASE("overlay: the game beside the options, Direct3D 7")
{
    overlay_picture::Direct3D7();
}

TEST_CASE("overlay: the game beside the options, Direct3D 8")
{
#ifdef _WIN64
    std::printf("  no 64-bit Direct3D 8 runtime, skipped\n");
#else
    overlay_picture::Direct3D8();
#endif
}

TEST_CASE("overlay: the game beside the options, OpenGL")
{
    overlay_picture::OpenGL();
}

TEST_CASE("overlay: the game beside the options, Vulkan")
{
    overlay_picture::VulkanFrames();
}
