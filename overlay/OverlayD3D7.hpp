#pragma once
#ifndef ASI_OVERLAY
#include "Disabled.hpp"
#else
#include <ddraw.h>
#pragma comment(lib, "dxguid.lib")
#include <d3d.h>
#include <wrl/client.h>
#include "OverlaySoftware.hpp"
#include <map>
#include "DirectDrawPicture.hpp"

namespace asi_overlay
{
    // One context for both the game's Direct3D renderer and its software fallback.
    class D3D7Overlay : public SoftwareOverlay
    {
        template<class T> using Ptr = Microsoft::WRL::ComPtr<T>;
        struct Image
        {
            Ptr<IDirectDrawSurface7> surface;
        };
        std::map<ImTextureData*, Image> images;
        Ptr<IDirect3DDevice7> device;
        Ptr<IDirectDraw7> draw;
        DDPIXELFORMAT format{};
        int limitX{}, limitY{};
        DirectDrawPicture<IDirectDrawSurface7> copy;

        void ReleasePicture()
        {
            copy.surface.Reset();
            picture = ImTextureID_Invalid;
        }

        static HRESULT CALLBACK Format(DDPIXELFORMAT* f, void* context)
        {
            auto& out = *static_cast<DDPIXELFORMAT*>(context);
            if ((f->dwFlags & (DDPF_RGB | DDPF_ALPHAPIXELS)) == (DDPF_RGB | DDPF_ALPHAPIXELS) &&
                (f->dwRGBBitCount == 16 || f->dwRGBBitCount == 32) &&
                std::popcount(f->dwRGBAlphaBitMask) > std::popcount(out.dwRGBAlphaBitMask)) out = *f;
            return D3DENUMRET_OK;
        }

        bool Upload(ImTextureData* t)
        {
            if (t->Status == ImTextureStatus_WantDestroy)
            {
                images.erase(t);
                t->SetTexID(ImTextureID_Invalid);
                t->SetStatus(ImTextureStatus_Destroyed);
                return true;
            }
            auto& image = images[t];
            if (!image.surface)
            {
                if (t->Width > limitX || t->Height > limitY) return false;
                DDSURFACEDESC2 desc{};
                desc.dwSize = sizeof(desc);
                desc.dwFlags = DDSD_CAPS | DDSD_WIDTH | DDSD_HEIGHT | DDSD_PIXELFORMAT;
                desc.dwWidth = t->Width;
                desc.dwHeight = t->Height;
                desc.ddpfPixelFormat = format;
                desc.ddsCaps.dwCaps = DDSCAPS_TEXTURE;
                desc.ddsCaps.dwCaps2 = DDSCAPS2_TEXTUREMANAGE;
                if (FAILED(draw->CreateSurface(&desc, &image.surface, nullptr)))
                {
                    desc.ddsCaps.dwCaps2 = 0;
                    desc.ddsCaps.dwCaps |= DDSCAPS_SYSTEMMEMORY;
                    if (FAILED(draw->CreateSurface(&desc, &image.surface, nullptr))) return false;
                }
            }
            else if (image.surface->IsLost() == DDERR_SURFACELOST)
            {
                if (FAILED(image.surface->Restore())) return false;
            }
            else if (t->Status == ImTextureStatus_OK) return true;
            DDSURFACEDESC2 lock{};
            lock.dwSize = sizeof(lock);
            if (FAILED(image.surface->Lock(nullptr, &lock, DDLOCK_WAIT | DDLOCK_WRITEONLY, nullptr)))
            {
                images.erase(t);
                return false;
            }
            auto pack = [](unsigned n, unsigned mask)
            {
                return mask ? (((n & 255) * (mask >> std::countr_zero(mask)) + 127) / 255) << std::countr_zero(mask) : 0u;
            };
            for (int y = 0; y < t->Height; ++y)
            {
                auto src = static_cast<unsigned*>(t->GetPixelsAt(0, y));
                auto dst = static_cast<BYTE*>(lock.lpSurface) + y * lock.lPitch;
                for (int x = 0; x < t->Width; ++x)
                {
                    unsigned c = src[x];
                    unsigned p = pack(c, format.dwRBitMask) | pack(c >> 8, format.dwGBitMask) |
                        pack(c >> 16, format.dwBBitMask) | pack(c >> 24, format.dwRGBAlphaBitMask);
                    if (format.dwRGBBitCount == 16) reinterpret_cast<WORD*>(dst)[x] = WORD(p);
                    else reinterpret_cast<unsigned*>(dst)[x] = p;
                }
            }
            image.surface->Unlock(nullptr);
            t->SetTexID(ImTextureID(uintptr_t(t)));
            t->SetStatus(ImTextureStatus_OK);
            return true;
        }

        struct Vertex
        {
            float x, y, z, rhw;
            DWORD color;
            float u, v;
        };
        std::vector<Vertex> vertices;
        std::vector<WORD> indices;

        // Transformed vertices bypass clipping on some drivers. Clip each triangle before submission.
        static int Clip(Vertex* in, int n, Vertex* out, bool vertical, float edge, bool lower)
        {
            int count = 0;
            auto distance = [&](Vertex p) { return ((vertical ? p.y : p.x) - edge) * (lower ? 1.f : -1.f); };
            for (int i = 0; i < n; ++i)
            {
                auto a = in[i ? i - 1 : n - 1], b = in[i];
                float da = distance(a), db = distance(b);
                if ((da < 0) != (db < 0))
                {
                    float t = da / (da - db);
                    auto mix = [t](float x, float y) { return x + (y - x) * t; };
                    DWORD color = 0;
                    for (int s = 0; s < 32; s += 8)
                        color |= DWORD(mix(float((a.color >> s) & 255), float((b.color >> s) & 255)) + 0.5f) << s;
                    out[count++] = { mix(a.x, b.x), mix(a.y, b.y), 0, 1, color, mix(a.u, b.u), mix(a.v, b.v) };
                }
                if (db >= 0) out[count++] = b;
            }
            return count;
        }

        void Flush()
        {
            if (!indices.empty())
                device->DrawIndexedPrimitive(D3DPT_TRIANGLELIST, D3DFVF_XYZRHW | D3DFVF_DIFFUSE | D3DFVF_TEX1,
                    vertices.data(), DWORD(vertices.size()), indices.data(), DWORD(indices.size()), 0);
            vertices.clear();
            indices.clear();
        }

        void Render(ImDrawData* data)
        {
            for (auto list : data->CmdLists)
                for (auto& cmd : list->CmdBuffer)
                {
                    if (cmd.UserCallback)
                    {
                        if (cmd.UserCallback != ImDrawCallback_ResetRenderState) cmd.UserCallback(list, &cmd);
                        continue;
                    }
                    if (!cmd.ElemCount) continue;
                    if (cmd.GetTexID() == picture) device->SetTexture(0, copy.surface.Get());
                    else
                    {
                        auto image = images.find(reinterpret_cast<ImTextureData*>(uintptr_t(cmd.GetTexID())));
                        if (image == images.end()) continue;
                        device->SetTexture(0, image->second.surface.Get());
                    }
                    auto rect = cmd.ClipRect;
                    auto origin = data->DisplayPos;
                    for (unsigned i = 0; i + 2 < cmd.ElemCount; i += 3)
                    {
                        Vertex a[12], b[12];
                        for (unsigned j = 0; j < 3; ++j)
                        {
                            auto p = list->VtxBuffer.Data[cmd.VtxOffset + list->IdxBuffer.Data[cmd.IdxOffset + i + j]];
                            DWORD c = p.col;
                            a[j] = { p.pos.x, p.pos.y, 0, 1, (c & 0xff00ff00) | ((c & 255) << 16) | ((c >> 16) & 255), p.uv.x, p.uv.y };
                        }
                        int n = Clip(a, 3, b, false, std::max(rect.x, origin.x), true);
                        n = Clip(b, n, a, false, std::min(rect.z, origin.x + data->DisplaySize.x), false);
                        n = Clip(a, n, b, true, std::max(rect.y, origin.y), true);
                        n = Clip(b, n, a, true, std::min(rect.w, origin.y + data->DisplaySize.y), false);
                        if (n < 3) continue;
                        if (indices.size() > 65000) Flush();
                        WORD base = WORD(vertices.size());
                        for (int j = 0; j < n; ++j)
                        {
                            a[j].x -= origin.x + 0.5f;
                            a[j].y -= origin.y + 0.5f;
                            vertices.push_back(a[j]);
                            if (j >= 2) indices.insert(indices.end(), { base, WORD(base + j - 1), WORD(base + j) });
                        }
                    }
                    Flush();
                }
        }

    public:
        using SoftwareOverlay::Present;
        void Surface(HWND hwnd, HMODULE module, IDirectDrawSurface7* surface)
        {
            SoftwareOverlay::Present(hwnd, module, nullptr, 0, 0, 0, 0, 0, 0);
            if (!surface || !IsOpen() || surface->IsLost() != DD_OK)
                return;
            DDSURFACEDESC2 desc{};
            desc.dwSize = sizeof(desc);
            if (FAILED(surface->Lock(nullptr, &desc, DDLOCK_WAIT, nullptr)))
                return;
            auto& fmt = desc.ddpfPixelFormat;
            if ((fmt.dwFlags & DDPF_RGB) && (fmt.dwRGBBitCount == 16 || fmt.dwRGBBitCount == 32))
                SoftwareOverlay::Present(hwnd, module, desc.lpSurface, desc.lPitch, desc.dwWidth, desc.dwHeight,
                    fmt.dwRBitMask, fmt.dwGBitMask, fmt.dwBBitMask);
            surface->Unlock(nullptr);
        }

        void BeforeReset()
        {
            ReleasePicture();
            SoftwareOverlay::BeforeReset();
            images.clear();
            draw.Reset();
            device.Reset();
            format = {};
        }
        void ShutdownRenderer()
        {
            BeforeReset();
            SoftwareOverlay::ShutdownRenderer();
        }

        // Inside the game's scene, just before EndScene. False asks the caller to use the final surface.
        bool Present(HWND hwnd, HMODULE module, IDirect3DDevice7* current)
        {
            SoftwareOverlay::Present(hwnd, module, nullptr, 0, 0, 0, 0, 0, 0);
            if (copy.surface && !WantsPicture()) ReleasePicture();
            if (!current || !context || !IsOpen())
            {
                if (device) BeforeReset();
                return false;
            }
            Scope scope(*this);
            Ptr<IDirectDrawSurface7> target;
            DDSURFACEDESC2 desc{};
            desc.dwSize = sizeof(desc);
            if (FAILED(current->GetRenderTarget(&target)) || FAILED(target->GetSurfaceDesc(&desc))) return false;
            if (device.Get() != current)
            {
                BeforeReset();
                Ptr<IUnknown> owner;
                D3DDEVICEDESC7 caps{};
                if (FAILED(target->GetDDInterface(reinterpret_cast<void**>(owner.GetAddressOf()))) || FAILED(owner->QueryInterface(IID_IDirectDraw7, reinterpret_cast<void**>(draw.GetAddressOf()))) ||
                    FAILED(current->GetCaps(&caps)) || FAILED(current->EnumTextureFormats(Format, &format)) || !format.dwSize) return false;
                auto& platform = ImGui::GetPlatformIO();
                limitX = platform.Renderer_TextureMaxWidth = int(std::min<DWORD>(caps.dwMaxTextureWidth, 4096));
                limitY = platform.Renderer_TextureMaxHeight = int(std::min<DWORD>(caps.dwMaxTextureHeight, 4096));
                copy.Limits(caps);
                device = current;
            }
            if (WantsPicture())
            {
                SoftwareOverlay::BeforeReset();
                if (copy.Copy(draw.Get(), target.Get(), desc, limitX, limitY))
                    picture = ImTextureID(uintptr_t(copy.surface.Get()));
                else ReleasePicture();
            }
            NewFrame();
            auto data = ImGui::GetDrawData();
            if (!data) return false;
            if (data->Textures)
                for (auto texture : *data->Textures)
                    if (!Upload(texture)) return false;
            ScaleD3D9DrawData(data, float(desc.dwWidth), float(desc.dwHeight));
            Ptr<IDirectDrawSurface7> previous;
            if (FAILED(device->GetTexture(0, &previous))) return false;
            struct State { D3DRENDERSTATETYPE key; DWORD value, saved{}; };
            State states[] = {
                { D3DRENDERSTATE_ZENABLE, FALSE }, { D3DRENDERSTATE_ZWRITEENABLE, FALSE }, { D3DRENDERSTATE_FOGENABLE, FALSE },
                { D3DRENDERSTATE_ALPHATESTENABLE, FALSE }, { D3DRENDERSTATE_ALPHABLENDENABLE, TRUE },
                { D3DRENDERSTATE_SRCBLEND, D3DBLEND_SRCALPHA }, { D3DRENDERSTATE_DESTBLEND, D3DBLEND_INVSRCALPHA },
                { D3DRENDERSTATE_CULLMODE, D3DCULL_NONE }, { D3DRENDERSTATE_SHADEMODE, D3DSHADE_GOURAUD },
                { D3DRENDERSTATE_FILLMODE, D3DFILL_SOLID }, { D3DRENDERSTATE_COLORKEYENABLE, FALSE },
                { D3DRENDERSTATE_SPECULARENABLE, FALSE }, { D3DRENDERSTATE_STENCILENABLE, FALSE } };
            struct Stage { DWORD index; D3DTEXTURESTAGESTATETYPE key; DWORD value, saved{}; };
            Stage stages[] = {
                { 0, D3DTSS_COLOROP, D3DTOP_MODULATE }, { 0, D3DTSS_COLORARG1, D3DTA_TEXTURE }, { 0, D3DTSS_COLORARG2, D3DTA_DIFFUSE },
                { 0, D3DTSS_ALPHAOP, D3DTOP_MODULATE }, { 0, D3DTSS_ALPHAARG1, D3DTA_TEXTURE }, { 0, D3DTSS_ALPHAARG2, D3DTA_DIFFUSE },
                { 0, D3DTSS_TEXCOORDINDEX, 0 }, { 0, D3DTSS_MINFILTER, D3DTFN_LINEAR }, { 0, D3DTSS_MAGFILTER, D3DTFG_LINEAR },
                { 0, D3DTSS_ADDRESSU, D3DTADDRESS_CLAMP }, { 0, D3DTSS_ADDRESSV, D3DTADDRESS_CLAMP },
                { 1, D3DTSS_COLOROP, D3DTOP_DISABLE } };
            for (auto& s : states) if (FAILED(device->GetRenderState(s.key, &s.saved))) return false;
            for (auto& s : stages) if (FAILED(device->GetTextureStageState(s.index, s.key, &s.saved))) return false;
            for (auto& s : states) device->SetRenderState(s.key, s.value);
            for (auto& s : stages) device->SetTextureStageState(s.index, s.key, s.value);
            Render(data);
            device->SetTexture(0, previous.Get());
            for (auto& s : stages) device->SetTextureStageState(s.index, s.key, s.saved);
            for (auto& s : states) device->SetRenderState(s.key, s.saved);
            return true;
        }
    };
}
#endif


