#pragma once
// Only builds that define ASI_OVERLAY (debug builds) have the overlay; the others get empty stubs
#ifndef ASI_OVERLAY
#include "Disabled.hpp"
#else
// The Direct3D 8 headers can't share a translation unit with the Direct3D 9 ones. A game's own copy may be included first.
#ifndef _D3D8_H_
#include <d3d8.h>
#endif
#include "Overlay.hpp"
#include <vector>

namespace asi_overlay
{
    // For games with an IDirect3DDevice8. Everything lives in managed or user memory, so a device reset loses nothing.
    class D3D8Overlay : public Overlay
    {
    public:
        // Call immediately before Present (after the game's EndScene/UI). `source` is the source rectangle the game gives
        // Present: a game in a window may keep a back buffer as large as the desktop and show only that part of it.
        // `window` is for games that make their device without a focus window.
        void Present(IDirect3DDevice8* current, HMODULE module, const RECT* source = nullptr, HWND window = nullptr)
        {
            if (!current) return;
            if (device != current)
            {
                ShutdownRenderer();
                D3DDEVICE_CREATION_PARAMETERS parameters{};
                if (FAILED(current->GetCreationParameters(&parameters))) return;
                if (!window) window = parameters.hFocusWindow;
                if (!window || !Initialize(window, module)) return;
                Scope scope(*this);
                auto& io = ImGui::GetIO();
                io.BackendRendererName = "OverlayD3D8";
                io.BackendFlags |= ImGuiBackendFlags_RendererHasVtxOffset | ImGuiBackendFlags_RendererHasTextures;
                D3DCAPS8 caps{};
                current->GetDeviceCaps(&caps);
                auto& platform = ImGui::GetPlatformIO();
                platform.Renderer_TextureMaxWidth = int(std::min<DWORD>(caps.MaxTextureWidth, 4096));
                platform.Renderer_TextureMaxHeight = int(std::min<DWORD>(caps.MaxTextureHeight, 4096));
                device = current;
                device->AddRef();
            }
            Scope scope(*this);
            if (copy && !WantsPicture()) BeforeReset();
            if (!IsOpen() || FAILED(device->TestCooperativeLevel())) return;
            IDirect3DSurface8* backbuffer = nullptr;
            if (FAILED(device->GetBackBuffer(0, D3DBACKBUFFER_TYPE_MONO, &backbuffer))) return;
            {
                SavedState state(device);
                if (state)
                {
                    device->SetRenderTarget(backbuffer, nullptr);
                    D3DSURFACE_DESC desc{};
                    backbuffer->GetDesc(&desc);
                    RECT area{ 0, 0, LONG(desc.Width), LONG(desc.Height) };
                    if (source && !IntersectRect(&area, &area, source)) area = { 0, 0, LONG(desc.Width), LONG(desc.Height) };
                    if (WantsPicture()) CopyPicture(backbuffer, desc, area);
                    bool ownScene = SUCCEEDED(device->BeginScene());
                    NewFrame();
                    ScaleD3D9DrawData(ImGui::GetDrawData(), float(area.right - area.left), float(area.bottom - area.top));
                    Render(ImGui::GetDrawData(), area.left, area.top);
                    if (ownScene) device->EndScene();
                }
            }
            backbuffer->Release();
        }

        void BeforeReset()
        {
            if (copy) copy->Release();
            if (read) read->Release();
            copy = nullptr;
            read = nullptr;
            picture = ImTextureID_Invalid;
        }

        void ShutdownRenderer()
        {
            if (!device) return;
            Scope scope(*this);
            SetOpen(false);
            BeforeReset();
            for (ImTextureData* texture : ImGui::GetPlatformIO().Textures)
                if (texture->RefCount == 1)
                {
                    texture->SetStatus(ImTextureStatus_WantDestroy);
                    UpdateTexture(texture);
                }
            auto& io = ImGui::GetIO();
            io.BackendRendererName = nullptr;
            io.BackendFlags &= ~(ImGuiBackendFlags_RendererHasVtxOffset | ImGuiBackendFlags_RendererHasTextures);
            if (scope.previous == context) scope.previous = nullptr;
            device->Release();
            device = nullptr;
            Shutdown();
        }

    private:
        IDirect3DDevice8* device = nullptr;
        IDirect3DTexture8* copy = nullptr;
        IDirect3DSurface8* read = nullptr;
        UINT copyWidth{}, copyHeight{};

        // CopyRects needs matching formats. Strip alpha while moving to a reset-safe texture.
        void CopyPicture(IDirect3DSurface8* source, const D3DSURFACE_DESC& desc, const RECT& area)
        {
            UINT w = area.right - area.left, h = area.bottom - area.top;
            // Resolve the whole multisampled buffer before cropping the visible part.
            bool resolve = desc.MultiSampleType != D3DMULTISAMPLE_NONE;
            UINT rw = resolve ? desc.Width : w, rh = resolve ? desc.Height : h;
            D3DSURFACE_DESC old{};
            if (read) read->GetDesc(&old);
            if (!read || old.Width != rw || old.Height != rh || old.Format != desc.Format ||
                copyWidth != w || copyHeight != h)
            {
                BeforeReset();
                if (desc.Format != D3DFMT_X8R8G8B8 && desc.Format != D3DFMT_A8R8G8B8 && desc.Format != D3DFMT_R5G6B5 &&
                    desc.Format != D3DFMT_X1R5G5B5 && desc.Format != D3DFMT_A1R5G5B5) return;
                if (FAILED(device->CreateImageSurface(rw, rh, desc.Format, &read)) ||
                    FAILED(device->CreateTexture(w, h, 1, 0, D3DFMT_X8R8G8B8, D3DPOOL_MANAGED, &copy))) return BeforeReset();
            }
            POINT origin{};
            D3DLOCKED_RECT src{}, dst{};
            copyWidth = w;
            copyHeight = h;
            bool full = rw == desc.Width && rh == desc.Height;
            auto copied = full ? device->CopyRects(source, nullptr, 0, read, nullptr) :
                device->CopyRects(source, &area, 1, read, &origin);
            if (FAILED(copied) || FAILED(read->LockRect(&src, resolve ? &area : nullptr, D3DLOCK_READONLY))) return BeforeReset();
            if (FAILED(copy->LockRect(0, &dst, nullptr, 0)))
            {
                read->UnlockRect();
                return BeforeReset();
            }
            for (UINT y = 0; y < h; ++y)
            {
                auto row = static_cast<const BYTE*>(src.pBits) + y * src.Pitch;
                auto out = reinterpret_cast<DWORD*>(static_cast<BYTE*>(dst.pBits) + y * dst.Pitch);
                if (desc.Format == D3DFMT_X8R8G8B8 || desc.Format == D3DFMT_A8R8G8B8) memcpy(out, row, w * 4);
                else
                {
                    bool rgb565 = desc.Format == D3DFMT_R5G6B5;
                    for (UINT x = 0; x < w; ++x)
                    {
                        unsigned c = reinterpret_cast<const WORD*>(row)[x];
                        unsigned r = (c >> (rgb565 ? 11 : 10)) & 31, g = (c >> 5) & (rgb565 ? 63 : 31);
                        out[x] = ((r * 255 / 31) << 16) | ((g * 255 / (rgb565 ? 63 : 31)) << 8) | ((c & 31) * 255 / 31);
                    }
                }
            }
            auto result = copy->UnlockRect(0);
            if (FAILED(read->UnlockRect()) || FAILED(result)) return BeforeReset();
            picture = ImTextureID(uintptr_t(copy));
        }

        struct Vertex { float x, y, z; D3DCOLOR color; float u, v; };
        std::vector<Vertex> vertices;

        // The device state of the game, put back when it goes. The state block has the render, stage and shader states;
        // the rest is read and set separately where the device lets it be read (a pure device doesn't).
        struct SavedState
        {
            IDirect3DDevice8* device;
            DWORD block = 0;
            IDirect3DSurface8* target = nullptr;
            IDirect3DSurface8* depth = nullptr;
            D3DVIEWPORT8 viewport{};
            D3DMATRIX world{}, view{}, projection{};
            IDirect3DVertexBuffer8* stream = nullptr;
            IDirect3DIndexBuffer8* indices = nullptr;
            UINT stride = 0, base = 0;
            std::array<IDirect3DBaseTexture8*, 8> textures{};
            DWORD vertexShader = 0, pixelShader = 0;
            bool hasViewport = false, hasTransforms = false, hasStream = false, hasIndices = false, hasVertexShader = false, hasPixelShader = false;

            explicit SavedState(IDirect3DDevice8* current) : device(current)
            {
                if (FAILED(device->GetRenderTarget(&target))) return;
                device->GetDepthStencilSurface(&depth);
                if (FAILED(device->CreateStateBlock(D3DSBT_ALL, &block))) { block = 0; return; }
                hasViewport = SUCCEEDED(device->GetViewport(&viewport));
                hasTransforms = SUCCEEDED(device->GetTransform(D3DTS_WORLD, &world)) && SUCCEEDED(device->GetTransform(D3DTS_VIEW, &view)) &&
                    SUCCEEDED(device->GetTransform(D3DTS_PROJECTION, &projection));
                hasStream = SUCCEEDED(device->GetStreamSource(0, &stream, &stride));
                hasIndices = SUCCEEDED(device->GetIndices(&indices, &base));
                hasVertexShader = SUCCEEDED(device->GetVertexShader(&vertexShader));
                hasPixelShader = SUCCEEDED(device->GetPixelShader(&pixelShader));
                for (DWORD stage = 0; stage < textures.size(); ++stage)
                    if (FAILED(device->GetTexture(stage, &textures[stage]))) textures[stage] = nullptr;
            }
            ~SavedState()
            {
                if (block)
                {
                    device->SetRenderTarget(target, depth); // resets the viewport: before the rest
                    if (hasIndices) device->SetIndices(indices, base);
                    if (hasStream) device->SetStreamSource(0, stream, stride);
                    for (DWORD stage = 0; stage < textures.size(); ++stage)
                        if (textures[stage]) device->SetTexture(stage, textures[stage]);
                    device->ApplyStateBlock(block);
                    device->DeleteStateBlock(block);
                    if (hasVertexShader) device->SetVertexShader(vertexShader);
                    if (hasPixelShader) device->SetPixelShader(pixelShader);
                    if (hasTransforms)
                    {
                        device->SetTransform(D3DTS_WORLD, &world);
                        device->SetTransform(D3DTS_VIEW, &view);
                        device->SetTransform(D3DTS_PROJECTION, &projection);
                    }
                    if (hasViewport) device->SetViewport(&viewport);
                }
                for (auto texture : textures) if (texture) texture->Release();
                if (stream) stream->Release();
                if (indices) indices->Release();
                if (depth) depth->Release();
                if (target) target->Release();
            }
            SavedState(const SavedState&) = delete;
            SavedState& operator=(const SavedState&) = delete;
            explicit operator bool() const { return block != 0; }
        };

        static D3DCOLOR Color(ImU32 c) { return (c & 0xFF00FF00) | ((c & 0xFF0000) >> 16) | ((c & 0xFF) << 16); } // RGBA -> ARGB

        void UpdateTexture(ImTextureData* data)
        {
            auto texture = reinterpret_cast<IDirect3DTexture8*>(uintptr_t(data->TexID));
            if (data->Status == ImTextureStatus_WantDestroy)
            {
                if (texture) texture->Release();
                data->SetTexID(ImTextureID_Invalid);
                data->SetStatus(ImTextureStatus_Destroyed);
                return;
            }
            RECT area{ 0, 0, data->Width, data->Height };
            if (data->Status == ImTextureStatus_WantCreate)
            {
                if (FAILED(device->CreateTexture(data->Width, data->Height, 1, 0, D3DFMT_A8R8G8B8, D3DPOOL_MANAGED, &texture))) return;
            }
            else if (data->Status == ImTextureStatus_WantUpdates)
                area = { data->UpdateRect.x, data->UpdateRect.y, data->UpdateRect.x + data->UpdateRect.w, data->UpdateRect.y + data->UpdateRect.h };
            else
                return;
            D3DLOCKED_RECT locked{};
            if (FAILED(texture->LockRect(0, &locked, &area, 0)))
            {
                if (data->Status == ImTextureStatus_WantCreate) texture->Release();
                return;
            }
            for (int y = area.top; y < area.bottom; ++y)
            {
                auto from = static_cast<const ImU32*>(data->GetPixelsAt(area.left, y));
                auto to = reinterpret_cast<D3DCOLOR*>(static_cast<BYTE*>(locked.pBits) + (y - area.top) * locked.Pitch);
                std::transform(from, from + (area.right - area.left), to, Color);
            }
            texture->UnlockRect(0);
            data->SetTexID(ImTextureID(uintptr_t(texture)));
            data->SetStatus(ImTextureStatus_OK);
        }

        void SetStates()
        {
            for (DWORD stage = 1; stage < 8; ++stage) device->SetTexture(stage, nullptr);
            device->SetPixelShader(0);
            device->SetVertexShader(D3DFVF_XYZ | D3DFVF_DIFFUSE | D3DFVF_TEX1);
            static constexpr std::pair<D3DRENDERSTATETYPE, DWORD> render[] = {
                { D3DRS_FILLMODE, D3DFILL_SOLID }, { D3DRS_SHADEMODE, D3DSHADE_GOURAUD }, { D3DRS_CULLMODE, D3DCULL_NONE },
                { D3DRS_ZENABLE, D3DZB_FALSE }, { D3DRS_ZWRITEENABLE, FALSE }, { D3DRS_STENCILENABLE, FALSE },
                { D3DRS_ALPHATESTENABLE, FALSE }, { D3DRS_ALPHABLENDENABLE, TRUE }, { D3DRS_BLENDOP, D3DBLENDOP_ADD },
                { D3DRS_SRCBLEND, D3DBLEND_SRCALPHA }, { D3DRS_DESTBLEND, D3DBLEND_INVSRCALPHA },
                { D3DRS_FOGENABLE, FALSE }, { D3DRS_SPECULARENABLE, FALSE }, { D3DRS_LIGHTING, FALSE }, { D3DRS_VERTEXBLEND, D3DVBF_DISABLE },
                { D3DRS_INDEXEDVERTEXBLENDENABLE, FALSE }, { D3DRS_CLIPPING, TRUE }, { D3DRS_CLIPPLANEENABLE, 0 }, { D3DRS_ZBIAS, 0 },
                { D3DRS_EDGEANTIALIAS, FALSE }, { D3DRS_MULTISAMPLEANTIALIAS, FALSE }, { D3DRS_WRAP0, 0 },
                { D3DRS_COLORWRITEENABLE, D3DCOLORWRITEENABLE_RED | D3DCOLORWRITEENABLE_GREEN | D3DCOLORWRITEENABLE_BLUE } };
            for (auto [state, value] : render) device->SetRenderState(state, value);
            static constexpr std::pair<D3DTEXTURESTAGESTATETYPE, DWORD> stages[] = {
                { D3DTSS_COLOROP, D3DTOP_MODULATE }, { D3DTSS_COLORARG1, D3DTA_TEXTURE }, { D3DTSS_COLORARG2, D3DTA_DIFFUSE },
                { D3DTSS_ALPHAOP, D3DTOP_MODULATE }, { D3DTSS_ALPHAARG1, D3DTA_TEXTURE }, { D3DTSS_ALPHAARG2, D3DTA_DIFFUSE },
                { D3DTSS_RESULTARG, D3DTA_CURRENT }, { D3DTSS_TEXCOORDINDEX, 0 }, { D3DTSS_TEXTURETRANSFORMFLAGS, D3DTTFF_DISABLE },
                { D3DTSS_MINFILTER, D3DTEXF_LINEAR }, { D3DTSS_MAGFILTER, D3DTEXF_LINEAR }, { D3DTSS_MIPFILTER, D3DTEXF_NONE },
                { D3DTSS_MIPMAPLODBIAS, 0 }, { D3DTSS_MAXMIPLEVEL, 0 }, { D3DTSS_ADDRESSU, D3DTADDRESS_CLAMP }, { D3DTSS_ADDRESSV, D3DTADDRESS_CLAMP } };
            for (auto [state, value] : stages) device->SetTextureStageState(0, state, value);
            device->SetTextureStageState(1, D3DTSS_COLOROP, D3DTOP_DISABLE);
            device->SetTextureStageState(1, D3DTSS_ALPHAOP, D3DTOP_DISABLE);
            D3DMATRIX identity{};
            identity._11 = identity._22 = identity._33 = identity._44 = 1.0f;
            device->SetTransform(D3DTS_WORLD, &identity);
            device->SetTransform(D3DTS_VIEW, &identity);
        }

        // Direct3D 8 has no scissor test: the viewport is the clip rectangle, with a projection that keeps every pixel in place
        void Clip(const RECT& area, LONG x, LONG y)
        {
            D3DVIEWPORT8 viewport{ DWORD(area.left + x), DWORD(area.top + y), DWORD(area.right - area.left), DWORD(area.bottom - area.top), 0.0f, 1.0f };
            device->SetViewport(&viewport);
            // Samples are at pixel centres; ImGui's coordinates are pixel corners
            float left = area.left + 0.5f, top = area.top + 0.5f, width = float(viewport.Width), height = float(viewport.Height);
            D3DMATRIX projection{};
            projection._11 = 2.0f / width;
            projection._22 = -2.0f / height;
            projection._33 = projection._43 = 0.5f;
            projection._41 = -1.0f - 2.0f * left / width;
            projection._42 = 1.0f + 2.0f * top / height;
            projection._44 = 1.0f;
            device->SetTransform(D3DTS_PROJECTION, &projection);
        }

        void Render(ImDrawData* data, LONG x, LONG y)
        {
            if (!data || data->DisplaySize.x <= 0 || data->DisplaySize.y <= 0) return;
            if (data->Textures)
                for (ImTextureData* texture : *data->Textures)
                    if (texture->Status != ImTextureStatus_OK) UpdateTexture(texture);
            SetStates();
            auto origin = data->DisplayPos;
            for (const ImDrawList* list : data->CmdLists)
            {
                vertices.resize(list->VtxBuffer.Size);
                std::transform(list->VtxBuffer.begin(), list->VtxBuffer.end(), vertices.begin(), [&](const ImDrawVert& v)
                {
                    return Vertex{ v.pos.x - origin.x, v.pos.y - origin.y, 0.0f, Color(v.col), v.uv.x, v.uv.y };
                });
                for (auto& command : list->CmdBuffer)
                {
                    if (command.UserCallback)
                    {
                        if (command.UserCallback != ImDrawCallback_ResetRenderState) command.UserCallback(list, &command);
                        continue;
                    }
                    // A viewport outside the target is an error, unlike a scissor rectangle
                    RECT clip{ std::max(LONG(command.ClipRect.x - origin.x), 0L), std::max(LONG(command.ClipRect.y - origin.y), 0L),
                        LONG(std::min(command.ClipRect.z - origin.x, data->DisplaySize.x)), LONG(std::min(command.ClipRect.w - origin.y, data->DisplaySize.y)) };
                    if (clip.right <= clip.left || clip.bottom <= clip.top || command.ElemCount == 0) continue;
                    Clip(clip, x, y);
                    device->SetTexture(0, reinterpret_cast<IDirect3DTexture8*>(uintptr_t(command.GetTexID())));
                    device->DrawIndexedPrimitiveUP(D3DPT_TRIANGLELIST, 0, UINT(list->VtxBuffer.Size - int(command.VtxOffset)), command.ElemCount / 3,
                        list->IdxBuffer.Data + command.IdxOffset, sizeof(ImDrawIdx) == 2 ? D3DFMT_INDEX16 : D3DFMT_INDEX32,
                        vertices.data() + command.VtxOffset, sizeof(Vertex));
                }
            }
        }
    };
}
#endif
