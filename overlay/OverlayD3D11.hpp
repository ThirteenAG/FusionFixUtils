#pragma once
#include <d3d11.h>
#include <dxgi.h>
// Only builds that define ASI_OVERLAY (debug builds) have the overlay; the others get empty stubs
#ifndef ASI_OVERLAY
#include "Disabled.hpp"
#else
#include "Overlay.hpp"
#include "backends/imgui_impl_dx11.h"

namespace asi_overlay
{
    class D3D11Overlay : public Overlay
    {
    public:
        void Present(IDXGISwapChain* swapchain, HMODULE module)
        {
            if (!swapchain) return;
            ID3D11Device* current = nullptr;
            if (FAILED(swapchain->GetDevice(__uuidof(ID3D11Device), reinterpret_cast<void**>(&current)))) return;
            if (device != current)
            {
                ShutdownRenderer();
                DXGI_SWAP_CHAIN_DESC desc{}; swapchain->GetDesc(&desc);
                if (!Initialize(desc.OutputWindow, module)) { current->Release(); return; }
                Scope scope(*this);
                current->GetImmediateContext(&immediate);
                if (!ImGui_ImplDX11_Init(current, immediate))
                {
                    immediate->Release(); immediate = nullptr; current->Release(); return;
                }
                device = current;
            }
            current->Release();
            Scope scope(*this);
            if (!IsOpen()) return;
            // No retained backbuffer: ResizeBuffers does not depend on closing the overlay.
            ID3D11Texture2D* texture = nullptr;
            if (FAILED(swapchain->GetBuffer(0, __uuidof(ID3D11Texture2D), reinterpret_cast<void**>(&texture)))) return;
            ID3D11RenderTargetView* target = nullptr;
            D3D11_TEXTURE2D_DESC desc{}; texture->GetDesc(&desc);
            auto result = device->CreateRenderTargetView(texture, nullptr, &target);
            if (SUCCEEDED(result)) CopyPicture(texture, desc);
            texture->Release();
            if (FAILED(result)) return;
            std::array<ID3D11RenderTargetView*, D3D11_SIMULTANEOUS_RENDER_TARGET_COUNT> oldTargets{};
            ID3D11DepthStencilView* depth = nullptr;
            immediate->OMGetRenderTargets(UINT(oldTargets.size()), oldTargets.data(), &depth);
            // Upstream ImGui deliberately clears HS/DS/CS without restoring them.
            // Games with tessellation or compute passes need those stages preserved too.
            ID3D11HullShader* hull = nullptr;
            ID3D11DomainShader* domain = nullptr;
            ID3D11ComputeShader* compute = nullptr;
            std::array<ID3D11ClassInstance*, 256> hullInstances{}, domainInstances{}, computeInstances{};
            UINT hullCount = 256, domainCount = 256, computeCount = 256;
            immediate->HSGetShader(&hull, hullInstances.data(), &hullCount);
            immediate->DSGetShader(&domain, domainInstances.data(), &domainCount);
            immediate->CSGetShader(&compute, computeInstances.data(), &computeCount);
            immediate->OMSetRenderTargets(1, &target, nullptr);
            ImGui_ImplDX11_NewFrame();
            NewFrame(float(desc.Width), float(desc.Height), true);
            ImGui_ImplDX11_RenderDrawData(ImGui::GetDrawData());
            immediate->HSSetShader(hull, hullInstances.data(), hullCount);
            immediate->DSSetShader(domain, domainInstances.data(), domainCount);
            immediate->CSSetShader(compute, computeInstances.data(), computeCount);
            if (hull) hull->Release();
            if (domain) domain->Release();
            if (compute) compute->Release();
            for (UINT i = 0; i < hullCount; ++i) if (hullInstances[i]) hullInstances[i]->Release();
            for (UINT i = 0; i < domainCount; ++i) if (domainInstances[i]) domainInstances[i]->Release();
            for (UINT i = 0; i < computeCount; ++i) if (computeInstances[i]) computeInstances[i]->Release();
            immediate->OMSetRenderTargets(UINT(oldTargets.size()), oldTargets.data(), depth);
            for (auto old : oldTargets) if (old) old->Release();
            if (depth) depth->Release(); target->Release();
        }

        void ShutdownRenderer()
        {
            if (!device) return;
            Scope scope(*this);
            SetOpen(false);
            ReleasePicture();
            if (opaque) opaque->Release();
            opaque = nullptr;
            ImGui_ImplDX11_Shutdown();
            if (scope.previous == context) scope.previous = nullptr;
            immediate->Release(); immediate = nullptr;
            device = nullptr; // ImGui backend owned the device reference
            Shutdown();
        }
    private:
        ID3D11Device* device = nullptr;
        ID3D11DeviceContext* immediate = nullptr;
        ID3D11Texture2D* copy = nullptr;
        ID3D11ShaderResourceView* view = nullptr;
        ID3D11ShaderResourceView* half = nullptr;
        ID3D11BlendState* opaque = nullptr;

        void ReleasePicture()
        {
            if (half) half->Release();
            if (view) view->Release();
            half = nullptr;
            if (copy) copy->Release();
            view = nullptr;
            copy = nullptr;
            picture = ImTextureID_Invalid;
        }

        // Drawn from the half size: the frame in the menu is smaller still
        void CopyPicture(ID3D11Texture2D* source, const D3D11_TEXTURE2D_DESC& from)
        {
            if (!WantsPicture()) return ReleasePicture();
            D3D11_TEXTURE2D_DESC to{};
            if (copy) copy->GetDesc(&to);
            if (to.Width != from.Width || to.Height != from.Height || to.Format != from.Format)
            {
                ReleasePicture();
                to = {};
                to.Width = from.Width;
                to.Height = from.Height;
                to.Format = from.Format;
                to.MipLevels = from.Width > 1 && from.Height > 1 ? 2 : 1;
                to.ArraySize = 1;
                to.SampleDesc.Count = 1;
                to.BindFlags = D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_RENDER_TARGET;
                to.MiscFlags = D3D11_RESOURCE_MISC_GENERATE_MIPS;
                D3D11_SHADER_RESOURCE_VIEW_DESC last{};
                last.Format = to.Format;
                last.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D;
                last.Texture2D = { to.MipLevels - 1, 1 };
                if (FAILED(device->CreateTexture2D(&to, nullptr, &copy)) || FAILED(device->CreateShaderResourceView(copy, nullptr, &view)) ||
                    FAILED(device->CreateShaderResourceView(copy, &last, &half)))
                    return ReleasePicture();
            }
            if (!opaque)
            {
                D3D11_BLEND_DESC blend{};
                blend.RenderTarget[0].RenderTargetWriteMask = D3D11_COLOR_WRITE_ENABLE_ALL;
                if (FAILED(device->CreateBlendState(&blend, &opaque))) return ReleasePicture();
                pictureOpaque = [](const ImDrawList*, const ImDrawCmd* command)
                {
                    auto self = static_cast<D3D11Overlay*>(static_cast<Overlay*>(command->UserCallbackData));
                    self->immediate->OMSetBlendState(self->opaque, nullptr, 0xffffffff);
                };
            }
            if (from.SampleDesc.Count > 1) immediate->ResolveSubresource(copy, 0, source, 0, from.Format);
            else immediate->CopySubresourceRegion(copy, 0, 0, 0, 0, source, 0, nullptr);
            immediate->GenerateMips(view);
            picture = ImTextureID(uintptr_t(half));
        }
    };
}
#endif
