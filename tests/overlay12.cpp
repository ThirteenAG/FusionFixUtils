// overlay/OverlayD3D12.hpp on the software device: closed it leaves the back buffer alone, open it draws, and it
// survives resizing, a back buffer format change and another queue, with the debug layer's errors counted if it is there.
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <d3d12sdklayers.h>
#include "../overlay/OverlayD3D12.hpp"
#include "check.h"
#include "overlaypicture.h"
#include <wrl/client.h>

using Microsoft::WRL::ComPtr;

namespace
{
    struct Renderer
    {
        HWND window = CreateWindowW(L"STATIC", L"", WS_POPUP, 0, 0, 1280, 720, nullptr, nullptr, nullptr, nullptr);
        ComPtr<IDXGIFactory4> factory;
        ComPtr<ID3D12Device> device;
        ComPtr<ID3D12CommandQueue> queue;
        ComPtr<IDXGISwapChain3> chain;
        ComPtr<ID3D12CommandAllocator> allocator;
        ComPtr<ID3D12GraphicsCommandList> list;
        ComPtr<ID3D12Fence> fence;
        UINT64 value = 0;

        bool Start()
        {
            ComPtr<ID3D12Debug> debug;
            if (SUCCEEDED(D3D12GetDebugInterface(IID_PPV_ARGS(&debug)))) debug->EnableDebugLayer();
            ComPtr<IDXGIAdapter> adapter;
            return SUCCEEDED(CreateDXGIFactory1(IID_PPV_ARGS(&factory))) && SUCCEEDED(factory->EnumWarpAdapter(IID_PPV_ARGS(&adapter))) &&
                SUCCEEDED(D3D12CreateDevice(adapter.Get(), D3D_FEATURE_LEVEL_11_0, IID_PPV_ARGS(&device))) && NewQueue() &&
                SUCCEEDED(device->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT, IID_PPV_ARGS(&allocator))) &&
                SUCCEEDED(device->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT, allocator.Get(), nullptr, IID_PPV_ARGS(&list))) &&
                SUCCEEDED(list->Close()) && SUCCEEDED(device->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&fence)));
        }
        bool NewQueue()
        {
            chain.Reset();
            D3D12_COMMAND_QUEUE_DESC desc{ D3D12_COMMAND_LIST_TYPE_DIRECT };
            if (FAILED(device->CreateCommandQueue(&desc, IID_PPV_ARGS(queue.ReleaseAndGetAddressOf())))) return false;
            DXGI_SWAP_CHAIN_DESC1 swap{ 1280, 720, DXGI_FORMAT_R8G8B8A8_UNORM, FALSE, { 1, 0 }, DXGI_USAGE_RENDER_TARGET_OUTPUT, 2 };
            swap.SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD;
            ComPtr<IDXGISwapChain1> created;
            return SUCCEEDED(factory->CreateSwapChainForHwnd(queue.Get(), window, &swap, nullptr, nullptr, &created)) && SUCCEEDED(created.As(&chain));
        }
        void Flush()
        {
            queue->Signal(fence.Get(), ++value);
            fence->SetEventOnCompletion(value, nullptr);
        }
        // Pixels that aren't black after the overlay's Present. The last frame's back buffer is cleared first.
        size_t Frame(asi_overlay::D3D12Overlay& overlay, overlay_picture::Image* image = nullptr)
        {
            ComPtr<ID3D12Resource> target;
            chain->GetBuffer(chain->GetCurrentBackBufferIndex(), IID_PPV_ARGS(&target));
            auto desc = target->GetDesc();
            ComPtr<ID3D12DescriptorHeap> heap;
            D3D12_DESCRIPTOR_HEAP_DESC heapDesc{ D3D12_DESCRIPTOR_HEAP_TYPE_RTV, 1 };
            device->CreateDescriptorHeap(&heapDesc, IID_PPV_ARGS(&heap));
            auto view = heap->GetCPUDescriptorHandleForHeapStart();
            device->CreateRenderTargetView(target.Get(), nullptr, view);
            Record([&]
            {
                Transition(target.Get(), D3D12_RESOURCE_STATE_PRESENT, D3D12_RESOURCE_STATE_RENDER_TARGET);
                float black[4]{};
                list->ClearRenderTargetView(view, black, 0, nullptr);
                if (image)
                {
                    float red[]{ 200 / 255.f, 0, 0, 0 }, green[]{ 0, 200 / 255.f, 0, 0 };
                    D3D12_RECT right{ LONG(desc.Width / 2), 0, LONG(desc.Width), LONG(desc.Height) };
                    list->ClearRenderTargetView(view, red, 0, nullptr);
                    list->ClearRenderTargetView(view, green, 1, &right);
                }
                Transition(target.Get(), D3D12_RESOURCE_STATE_RENDER_TARGET, D3D12_RESOURCE_STATE_PRESENT);
            });
            overlay.Present(chain.Get(), GetModuleHandleW(nullptr));

            D3D12_PLACED_SUBRESOURCE_FOOTPRINT layout{};
            UINT64 size = 0;
            device->GetCopyableFootprints(&desc, 0, 1, 0, &layout, nullptr, nullptr, &size);
            D3D12_HEAP_PROPERTIES readHeap{ D3D12_HEAP_TYPE_READBACK };
            D3D12_RESOURCE_DESC buffer{ D3D12_RESOURCE_DIMENSION_BUFFER, 0, size, 1, 1, 1, DXGI_FORMAT_UNKNOWN, { 1, 0 }, D3D12_TEXTURE_LAYOUT_ROW_MAJOR };
            ComPtr<ID3D12Resource> read;
            device->CreateCommittedResource(&readHeap, D3D12_HEAP_FLAG_NONE, &buffer, D3D12_RESOURCE_STATE_COPY_DEST, nullptr, IID_PPV_ARGS(&read));
            Record([&]
            {
                Transition(target.Get(), D3D12_RESOURCE_STATE_PRESENT, D3D12_RESOURCE_STATE_COPY_SOURCE);
                D3D12_TEXTURE_COPY_LOCATION to{ read.Get(), D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT }, from{ target.Get(), D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX };
                to.PlacedFootprint = layout;
                from.SubresourceIndex = 0;
                list->CopyTextureRegion(&to, 0, 0, 0, &from, nullptr);
                Transition(target.Get(), D3D12_RESOURCE_STATE_COPY_SOURCE, D3D12_RESOURCE_STATE_PRESENT);
            });
            const uint8_t* data = nullptr;
            size_t drawn = 0;
            if (SUCCEEDED(read->Map(0, nullptr, reinterpret_cast<void**>(const_cast<uint8_t**>(&data)))))
            {
                for (UINT y = 0; y < desc.Height; ++y)
                    for (UINT x = 0; x < UINT(desc.Width); ++x)
                    {
                        auto c = reinterpret_cast<const uint32_t*>(data + y * layout.Footprint.RowPitch)[x];
                        drawn += (c & 0xFFFFFF) != 0;
                        if (image) image->push_back((c & 0xff00) | ((c & 255) << 16) | ((c >> 16) & 255));
                    }
                read->Unmap(0, nullptr);
            }
            chain->Present(0, 0);
            Flush(); // ResizeBuffers and a new queue need an idle GPU
            return drawn;
        }
        template<typename F>
        void Record(F&& commands)
        {
            allocator->Reset();
            list->Reset(allocator.Get(), nullptr);
            commands();
            list->Close();
            ID3D12CommandList* lists[] = { list.Get() };
            queue->ExecuteCommandLists(1, lists);
            Flush();
        }
        void Transition(ID3D12Resource* resource, D3D12_RESOURCE_STATES before, D3D12_RESOURCE_STATES after)
        {
            D3D12_RESOURCE_BARRIER barrier{ D3D12_RESOURCE_BARRIER_TYPE_TRANSITION };
            barrier.Transition = { resource, D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES, before, after };
            list->ResourceBarrier(1, &barrier);
        }
        // The debug layer's error messages, 0 without it (an optional Windows feature)
        UINT64 Errors()
        {
            ComPtr<ID3D12InfoQueue> info;
            if (FAILED(device.As(&info))) return 0;
            info->SetBreakOnSeverity(D3D12_MESSAGE_SEVERITY_CORRUPTION, FALSE);
            UINT64 errors = 0;
            for (UINT64 i = 0; i < info->GetNumStoredMessages(); ++i)
            {
                SIZE_T size = 0;
                info->GetMessage(i, nullptr, &size);
                std::vector<char> storage(size);
                auto message = reinterpret_cast<D3D12_MESSAGE*>(storage.data());
                if (SUCCEEDED(info->GetMessage(i, message, &size)) && message->Severity <= D3D12_MESSAGE_SEVERITY_ERROR)
                {
                    std::printf("  %s\n", message->pDescription);
                    ++errors;
                }
            }
            return errors;
        }
    };
}

TEST_CASE("overlay: D3D12 frames, resize, format and queue changes")
{
    Renderer renderer;
    REQUIRE(renderer.Start());
    renderer.Errors();                                  // errors are counted at the end, not raised as exceptions
    asi_overlay::D3D12Overlay overlay;
    CHECK(!overlay.SetQueue(renderer.device.Get()));    // a D3D11 device or anything else that isn't a queue
    CHECK(renderer.Frame(overlay) == 0);
    CHECK(!overlay.context);                            // nothing starts before the queue is known
    CHECK(overlay.SetQueue(renderer.queue.Get()));
    CHECK(renderer.Frame(overlay) == 0);
    REQUIRE(overlay.context);

    overlay.SetOpen(true);
    for (int i = 0; i < 8; ++i) renderer.Frame(overlay);
    CHECK(renderer.Frame(overlay) > 10000);
    overlay.SetOpen(false);
    CHECK(renderer.Frame(overlay) == 0);

    overlay.SetOpen(true);
    renderer.Frame(overlay);
    CHECK(SUCCEEDED(renderer.chain->ResizeBuffers(3, 1600, 900, DXGI_FORMAT_R8G8B8A8_UNORM, 0)));
    renderer.Frame(overlay);
    CHECK(renderer.Frame(overlay) > 10000);
    CHECK(SUCCEEDED(renderer.chain->ResizeBuffers(3, 1280, 720, DXGI_FORMAT_R10G10B10A2_UNORM, 0)));
    renderer.Frame(overlay);
    CHECK(renderer.Frame(overlay) > 10000);
    CHECK(overlay.IsOpen());

    REQUIRE(renderer.NewQueue());
    CHECK(overlay.SetQueue(renderer.queue.Get()));
    CHECK(renderer.Frame(overlay) == 0);                // another queue starts closed
    overlay.SetOpen(true);
    renderer.Frame(overlay);
    CHECK(renderer.Frame(overlay) > 10000);
    overlay.ShutdownRenderer();
    CHECK(!overlay.context);
    CHECK(renderer.Errors() == 0);
    DestroyWindow(renderer.window);
}

void overlay_picture::Direct3D12()
{
    Renderer renderer;
    if (!renderer.Start())
    {
        std::printf("  no Direct3D 12 device, skipped\n");
        DestroyWindow(renderer.window);
        return;
    }
    renderer.Errors();
    asi_overlay::D3D12Overlay overlay;
    REQUIRE(overlay.SetQueue(renderer.queue.Get()));
    auto frame = [&]
    {
        Image image;
        renderer.Frame(overlay, &image);
        REQUIRE(image.size() == Width * Height);
        return image;
    };
    Check(overlay, "d3d12", frame);
    overlay.framed = true;
    frame();
    REQUIRE(SUCCEEDED(renderer.chain->ResizeBuffers(3, 960, 540, DXGI_FORMAT_R8G8B8A8_UNORM, 0)));
    CHECK(renderer.Frame(overlay) > 10000);
    REQUIRE(SUCCEEDED(renderer.chain->ResizeBuffers(2, Width, Height, DXGI_FORMAT_R8G8B8A8_UNORM, 0)));
    frame();
    CHECK(overlay.picture != ImTextureID_Invalid);
    overlay.SetOpen(false);
    frame();
    CHECK(overlay.picture == ImTextureID_Invalid);
    overlay.ShutdownRenderer();
    CHECK(renderer.Errors() == 0);
    DestroyWindow(renderer.window);
}
