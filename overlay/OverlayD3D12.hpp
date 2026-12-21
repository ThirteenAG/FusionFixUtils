#pragma once
#include <d3d12.h>
#include <dxgi1_4.h>
// Only builds that define ASI_OVERLAY (debug builds) have the overlay; the others get empty stubs
#ifndef ASI_OVERLAY
#include "Disabled.hpp"
#else
#include "Overlay.hpp"
#include <array>
#include "backends/imgui_impl_dx12.h"

namespace asi_overlay
{
    class D3D12Overlay : public Overlay
    {
    public:
        // The queue the swap chain presents on: pass the "device" argument of the game's CreateSwapChain call. The
        // overlay draws nothing before it knows the queue. False when it isn't a D3D12 graphics queue.
        bool SetQueue(IUnknown* swapChainDevice)
        {
            ID3D12CommandQueue* found = nullptr;
            if (!swapChainDevice || FAILED(swapChainDevice->QueryInterface(IID_PPV_ARGS(&found)))) return false;
            if (found->GetDesc().Type != D3D12_COMMAND_LIST_TYPE_DIRECT) { found->Release(); return false; }
            std::lock_guard lock(queueMutex);
            if (nextQueue) nextQueue->Release();
            nextQueue = found;
            return true;
        }

        // Call immediately before Present. The back buffer is in the PRESENT state there.
        void Present(IDXGISwapChain* chain, HMODULE module)
        {
            if (!chain) return;
            TakeQueue();
            if (!queue) return;
            DXGI_SWAP_CHAIN_DESC chainDesc{};
            if (FAILED(chain->GetDesc(&chainDesc))) return;
            if (context && window != chainDesc.OutputWindow) StopOverlay();
            if (!Initialize(chainDesc.OutputWindow, module)) return;
            Scope scope(*this);
            if (copy && !WantsPicture()) ReleasePicture();
            if (!IsOpen()) return;

            // No retained back buffer: ResizeBuffers does not depend on closing the overlay
            IDXGISwapChain3* swapchain = nullptr;
            if (FAILED(chain->QueryInterface(IID_PPV_ARGS(&swapchain)))) return;
            ID3D12Resource* target = nullptr;
            auto result = swapchain->GetBuffer(swapchain->GetCurrentBackBufferIndex(), IID_PPV_ARGS(&target));
            swapchain->Release();
            if (FAILED(result)) return;
            auto desc = target->GetDesc();
            if (started && desc.Format != format) StopRenderer(); // HDR switched on or off
            if (started || StartRenderer(desc.Format)) Draw(target, desc);
            target->Release();
        }

        void ShutdownRenderer()
        {
            StopOverlay();
            if (queue) queue->Release();
            queue = nullptr;
        }

    private:
        static constexpr UINT FrameCount = 3, TextureCount = 64;
        struct Frame
        {
            ID3D12CommandAllocator* allocator = nullptr;
            UINT64 fence = 0;
        };
        std::mutex queueMutex;
        ID3D12CommandQueue* nextQueue = nullptr;
        ID3D12CommandQueue* queue = nullptr;
        ID3D12Device* device = nullptr;
        ID3D12GraphicsCommandList* list = nullptr;
        ID3D12DescriptorHeap* targets = nullptr;
        ID3D12DescriptorHeap* textures = nullptr;
        ID3D12Fence* fence = nullptr;
        HANDLE fenceEvent = nullptr;
        UINT64 fenceValue = 0;
        UINT textureStep = 0, frame = 0;
        std::array<Frame, FrameCount> frames{};
        std::array<bool, TextureCount> textureUsed{};
        DXGI_FORMAT format = DXGI_FORMAT_UNKNOWN;
        bool started = false;

        template<typename T>
        static void Release(T*& object)
        {
            if (object) object->Release();
            object = nullptr;
        }

        void TakeQueue()
        {
            ID3D12CommandQueue* next = nullptr;
            {
                std::lock_guard lock(queueMutex);
                next = std::exchange(nextQueue, nullptr);
            }
            if (!next) return;
            if (next == queue) { next->Release(); return; }
            ShutdownRenderer();
            queue = next;
        }

        void Wait(UINT64 value)
        {
            // A removed device completes every fence, so this never waits for a lost one
            if (!fence || fence->GetCompletedValue() >= value) return;
            if (SUCCEEDED(fence->SetEventOnCompletion(value, fenceEvent))) WaitForSingleObject(fenceEvent, INFINITE);
            else fence->SetEventOnCompletion(value, nullptr);
        }

        bool StartRenderer(DXGI_FORMAT backBuffer)
        {
            format = backBuffer;
            D3D12_DESCRIPTOR_HEAP_DESC targetHeap{ D3D12_DESCRIPTOR_HEAP_TYPE_RTV, 1, D3D12_DESCRIPTOR_HEAP_FLAG_NONE, 0 };
            D3D12_DESCRIPTOR_HEAP_DESC textureHeap{ D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV, TextureCount, D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE, 0 };
            fenceEvent = CreateEventW(nullptr, FALSE, FALSE, nullptr);
            bool ready = fenceEvent && SUCCEEDED(queue->GetDevice(IID_PPV_ARGS(&device))) &&
                SUCCEEDED(device->CreateDescriptorHeap(&targetHeap, IID_PPV_ARGS(&targets))) &&
                SUCCEEDED(device->CreateDescriptorHeap(&textureHeap, IID_PPV_ARGS(&textures))) &&
                SUCCEEDED(device->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&fence)));
            for (auto& slot : frames)
                ready = ready && SUCCEEDED(device->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT, IID_PPV_ARGS(&slot.allocator)));
            ready = ready && SUCCEEDED(device->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT, frames[0].allocator, nullptr, IID_PPV_ARGS(&list))) &&
                SUCCEEDED(list->Close());
            if (!ready) { ReleaseObjects(); return false; }
            textureStep = device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);

            ImGui_ImplDX12_InitInfo info;
            info.Device = device;
            info.CommandQueue = queue;
            info.NumFramesInFlight = FrameCount;
            info.RTVFormat = format;
            info.UserData = this;
            info.SrvDescriptorHeap = textures;
            info.SrvDescriptorAllocFn = [](ImGui_ImplDX12_InitInfo* i, D3D12_CPU_DESCRIPTOR_HANDLE* cpu, D3D12_GPU_DESCRIPTOR_HANDLE* gpu)
            {
                auto& o = *static_cast<D3D12Overlay*>(i->UserData);
                auto slot = std::find(o.textureUsed.begin(), o.textureUsed.end(), false);
                IM_ASSERT(slot != o.textureUsed.end());
                *slot = true;
                auto offset = SIZE_T(slot - o.textureUsed.begin()) * o.textureStep;
                *cpu = o.textures->GetCPUDescriptorHandleForHeapStart();
                *gpu = o.textures->GetGPUDescriptorHandleForHeapStart();
                cpu->ptr += offset;
                gpu->ptr += offset;
            };
            info.SrvDescriptorFreeFn = [](ImGui_ImplDX12_InitInfo* i, D3D12_CPU_DESCRIPTOR_HANDLE cpu, D3D12_GPU_DESCRIPTOR_HANDLE)
            {
                auto& o = *static_cast<D3D12Overlay*>(i->UserData);
                o.textureUsed[(cpu.ptr - o.textures->GetCPUDescriptorHandleForHeapStart().ptr) / o.textureStep] = false;
            };
            if (!ImGui_ImplDX12_Init(&info)) { ReleaseObjects(); return false; }
            return started = true;
        }

        ID3D12Resource* copy = nullptr;

        void ReleasePicture()
        {
            Wait(fenceValue);
            Release(copy);
            textureUsed.back() = false;
            picture = ImTextureID_Invalid;
        }

        void CopyPicture(ID3D12Resource* target, const D3D12_RESOURCE_DESC& desc)
        {
            if (copy)
            {
                auto old = copy->GetDesc();
                if (old.Width != desc.Width || old.Height != desc.Height) ReleasePicture();
            }
            if (!copy)
            {
                if (textureUsed.back()) return;
                D3D12_HEAP_PROPERTIES heap{ D3D12_HEAP_TYPE_DEFAULT };
                D3D12_RESOURCE_DESC image{ D3D12_RESOURCE_DIMENSION_TEXTURE2D, 0, desc.Width, desc.Height, 1, 1,
                    desc.Format, { 1, 0 }, D3D12_TEXTURE_LAYOUT_UNKNOWN };
                if (FAILED(device->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &image,
                    D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE, nullptr, IID_PPV_ARGS(&copy)))) return;
                textureUsed.back() = true;
                auto handle = textures->GetCPUDescriptorHandleForHeapStart();
                auto offset = (TextureCount - 1) * textureStep;
                handle.ptr += offset;
                D3D12_SHADER_RESOURCE_VIEW_DESC srv{};
                srv.Format = desc.Format;
                srv.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D;
                srv.Texture2D.MipLevels = 1;
                srv.Shader4ComponentMapping = D3D12_ENCODE_SHADER_4_COMPONENT_MAPPING(0, 1, 2, D3D12_SHADER_COMPONENT_MAPPING_FORCE_VALUE_1);
                device->CreateShaderResourceView(copy, &srv, handle);
                picture = textures->GetGPUDescriptorHandleForHeapStart().ptr + offset;
            }
            bool resolve = desc.SampleDesc.Count > 1;
            D3D12_RESOURCE_BARRIER barriers[2]{};
            barriers[0].Transition = { target, 0, D3D12_RESOURCE_STATE_PRESENT,
                resolve ? D3D12_RESOURCE_STATE_RESOLVE_SOURCE : D3D12_RESOURCE_STATE_COPY_SOURCE };
            barriers[1].Transition = { copy, 0, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE,
                resolve ? D3D12_RESOURCE_STATE_RESOLVE_DEST : D3D12_RESOURCE_STATE_COPY_DEST };
            list->ResourceBarrier(2, barriers);
            if (resolve) list->ResolveSubresource(copy, 0, target, 0, desc.Format);
            else
            {
                D3D12_TEXTURE_COPY_LOCATION to{ copy, D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX };
                D3D12_TEXTURE_COPY_LOCATION from{ target, D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX };
                list->CopyTextureRegion(&to, 0, 0, 0, &from, nullptr);
            }
            for (auto& barrier : barriers) std::swap(barrier.Transition.StateBefore, barrier.Transition.StateAfter);
            list->ResourceBarrier(2, barriers);
        }

        void Draw(ID3D12Resource* target, const D3D12_RESOURCE_DESC& desc)
        {
            auto& slot = frames[frame];
            Wait(slot.fence);
            if (FAILED(slot.allocator->Reset()) || FAILED(list->Reset(slot.allocator, nullptr))) return;
            if (WantsPicture()) CopyPicture(target, desc);
            auto view = targets->GetCPUDescriptorHandleForHeapStart();
            device->CreateRenderTargetView(target, nullptr, view); // read when recorded, so one descriptor is enough
            D3D12_RESOURCE_BARRIER barrier{};
            barrier.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
            barrier.Transition = { target, D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES, D3D12_RESOURCE_STATE_PRESENT, D3D12_RESOURCE_STATE_RENDER_TARGET };
            list->ResourceBarrier(1, &barrier);
            list->OMSetRenderTargets(1, &view, FALSE, nullptr);
            list->SetDescriptorHeaps(1, &textures);
            ImGui_ImplDX12_NewFrame();
            NewFrame(float(desc.Width), float(desc.Height), true);
            ImGui_ImplDX12_RenderDrawData(ImGui::GetDrawData(), list);
            std::swap(barrier.Transition.StateBefore, barrier.Transition.StateAfter);
            list->ResourceBarrier(1, &barrier);
            if (FAILED(list->Close())) return;
            ID3D12CommandList* lists[] = { list };
            queue->ExecuteCommandLists(1, lists);
            if (SUCCEEDED(queue->Signal(fence, ++fenceValue))) slot.fence = fenceValue;
            frame = (frame + 1) % FrameCount;
        }

        void ReleaseObjects()
        {
            Release(list);
            for (auto& slot : frames) { Release(slot.allocator); slot.fence = 0; }
            Release(targets);
            Release(textures);
            Release(fence);
            Release(device);
            if (fenceEvent) CloseHandle(fenceEvent);
            fenceEvent = nullptr;
            fenceValue = 0;
            frame = 0;
            textureUsed.fill(false);
            started = false;
        }

        // Inside a Scope
        void StopRenderer()
        {
            if (!started) return;
            Wait(fenceValue);
            if (copy) ReleasePicture();
            ImGui_ImplDX12_Shutdown();
            ReleaseObjects();
        }

        void StopOverlay()
        {
            if (!context) return;
            Scope scope(*this);
            SetOpen(false);
            StopRenderer();
            if (scope.previous == context) scope.previous = nullptr;
            Shutdown();
        }
    };
}
#endif
