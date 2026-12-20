#pragma once
#ifdef ASI_OVERLAY
#include <d3d10_1.h>
#include "DXBC.hpp"
#include "Editor.hpp"
#include <tuple>

namespace asi_overlay::shaders
{
    struct Capture10 : DXBCCatalog
    {
        using Device = ID3D10Device;
        static inline std::mutex registryMutex;
        static inline std::unordered_map<Device*, std::shared_ptr<Capture10>> devices;
        using Recording = RuntimeTable<Capture10>;
        static constexpr GUID key{ 0xe94ab04c, 0x40db, 0x4fe6, { 0x8e, 0x91, 0x6a, 0x5c, 0x74, 0xf3, 0x40, 0xf8 } };

        static Ptr<Recording> Read(Device* device)
        {
            return ReadTable<Recording>(device, key);
        }

        Ptr<Device> device;
        std::array<Shader*, 3> bound{};

        template<int Slot, class R, class... Args>
        static auto Method(R(STDMETHODCALLTYPE Device::*)(Args...))
        {
            return TableHook<Capture10, Slot, Device, R, Args...>{};
        }

        template<int Slot, auto Member>
        using Hook = decltype(Method<Slot>(Member));

        using WritePS = Hook<5, &Device::PSSetShader>;
        using WriteVS = Hook<7, &Device::VSSetShader>;
        using WriteGS = Hook<17, &Device::GSSetShader>;
        using ReadPS = Hook<41, &Device::PSGetShader>;
        using ReadVS = Hook<43, &Device::VSGetShader>;
        using ReadGS = Hook<49, &Device::GSGetShader>;
        using Stream = Hook<81, &Device::CreateGeometryShaderWithStreamOutput>;

        template<class T>
        void Refresh(Shader* shader, void(STDMETHODCALLTYPE* set)(Device*, T*))
        {
            if (shader)
                set(device.Get(), reinterpret_cast<T*>(shader->replacement ? shader->replacement : shader->original));
        }

        void RefreshBindings() override
        {
            Refresh(bound[0], WritePS::Previous(device.Get()));
            Refresh(bound[1], WriteVS::Previous(device.Get()));
            Refresh(bound[2], WriteGS::Previous(device.Get()));
        }

        template<class T, class Fn>
        void Created(Fn previous, const void* data, SIZE_T size, T** out)
        {
            Record(data, size, out, [this, previous](const Code& code, Ptr<IUnknown>& result)
            {
                Ptr<T> shader;
                auto hr = previous(device.Get(), code.data(), code.size() * 4, &shader);
                result = shader;
                return hr;
            });
        }

        void Created(Stream::Function previous, const void* data, SIZE_T size, const D3D10_SO_DECLARATION_ENTRY* decl,
            UINT count, UINT stride, ID3D10GeometryShader** out)
        {
            std::vector<D3D10_SO_DECLARATION_ENTRY> elements;
            std::vector<std::string> names;
            for (UINT i = 0; i < count; ++i)
            {
                elements.push_back(decl[i]);
                names.emplace_back(decl[i].SemanticName ? decl[i].SemanticName : "");
            }
            Record(data, size, out, [=, this](const Code& code, Ptr<IUnknown>& result) mutable
            {
                for (UINT i = 0; i < count; ++i)
                    elements[i].SemanticName = names[i].empty() ? nullptr : names[i].c_str();
                Ptr<ID3D10GeometryShader> shader;
                auto hr = previous(device.Get(), code.data(), code.size() * 4, elements.data(), count, stride, &shader);
                result = shader;
                return hr;
            });
        }

        template<int Slot, class Fn, class... Args>
        static auto Dispatch(Recording* record, Device* d, Fn previous, Args... args)
        {
            auto state = record->owner.lock();
            if (!state)
                return previous(d, args...);
            if constexpr (Slot >= 79)
            {
                auto hr = previous(d, args...);
                if (SUCCEEDED(hr) && !OverlayPass::drawing)
                    state->Created(previous, args...);
                return hr;
            }
            else
            {
                std::unique_lock lock(state->mutex);
                auto params = std::tie(args...);
                if constexpr (Slot == 5 || Slot == 7 || Slot == 17)
                {
                    constexpr int index = Slot == 5 ? 0 : Slot == 7 ? 1 : 2;
                    auto& shader = std::get<0>(params);
                    auto it = state->shaders.find(uintptr_t(shader));
                    auto s = it == state->shaders.end() ? nullptr : it->second;
                    state->bound[index] = s;
                    if (s && s->replacement)
                        shader = reinterpret_cast<std::remove_reference_t<decltype(shader)>>(s->replacement);
                }
                else if constexpr (Slot == 41 || Slot == 43 || Slot == 49)
                {
                    constexpr int index = Slot == 41 ? 0 : Slot == 43 ? 1 : 2;
                    previous(d, args...);
                    auto out = std::get<0>(params);
                    auto s = state->bound[index];
                    if (out && *out && s && uintptr_t(*out) == s->replacement)
                    {
                        (*out)->Release();
                        *out = reinterpret_cast<std::remove_reference_t<decltype(*out)>>(s->original);
                        (*out)->AddRef();
                    }
                    return;
                }
                else if constexpr (Slot == 69)
                {
                    state->bound.fill(nullptr);
                }
                else if (state->watching)
                {
                    bool hide{};
                    for (auto s : state->bound)
                    {
                        if (s)
                        {
                            ++s->draws;
                            hide |= s->hidden;
                        }
                    }
                    if (hide)
                        return;
                }
                lock.unlock();
                previous(d, args...);
            }
        }

        static std::shared_ptr<Capture10> Attach(Device* d)
        {
            std::lock_guard lock(registryMutex);
            auto& state = devices[d];
            if (state)
                return state;
            state = std::make_shared<Capture10>();
            state->device = d;
            if (auto existing = Read(d))
            {
                existing->owner = state;
                return state;
            }
            auto& current = *reinterpret_cast<void***>(d);
            Ptr<Recording> recording;
            recording.Attach(new Recording);
            recording->owner = state;
            recording->runtime = current;
            Ptr<ID3D10Device1> extended;
            int slots = SUCCEEDED(d->QueryInterface(IID_PPV_ARGS(&extended))) && extended.Get() == d ? 101 : 98;
            recording->table.assign(current, current + slots);
            auto table = recording->table.data();
            state->complete &= Hook<79, &Device::CreateVertexShader>::Install(table);
            state->complete &= Hook<80, &Device::CreateGeometryShader>::Install(table);
            state->complete &= Stream::Install(table);
            state->complete &= Hook<82, &Device::CreatePixelShader>::Install(table);
            state->complete &= WritePS::Install(table);
            state->complete &= WriteVS::Install(table);
            state->complete &= WriteGS::Install(table);
            state->complete &= ReadPS::Install(table);
            state->complete &= ReadVS::Install(table);
            state->complete &= ReadGS::Install(table);
            state->complete &= Hook<8, &Device::DrawIndexed>::Install(table);
            state->complete &= Hook<9, &Device::Draw>::Install(table);
            state->complete &= Hook<14, &Device::DrawIndexedInstanced>::Install(table);
            state->complete &= Hook<15, &Device::DrawInstanced>::Install(table);
            state->complete &= Hook<28, &Device::DrawAuto>::Install(table);
            state->complete &= Hook<69, &Device::ClearState>::Install(table);
            if (SUCCEEDED(d->SetPrivateDataInterface(key, recording.Get())))
                InterlockedExchangePointer(reinterpret_cast<void**>(&current), table);
            else
                state->complete = false;
            return state;
        }

        static void Detach(Device* d)
        {
            std::shared_ptr<Capture10> state;
            {
                std::lock_guard lock(registryMutex);
                auto it = devices.find(d);
                if (it == devices.end())
                    return;
                state = std::move(it->second);
                devices.erase(it);
            }
            std::lock_guard lock(state->mutex);
            for (auto& s : state->entries)
                if (s.replacement)
                    state->Drop(s);
            if (auto record = Read(d))
                record->owner.reset();
        }
    };

    inline void Attach10(ID3D10Device* device, bool frame = false)
    {
        if (!device)
            return;
        auto state = Capture10::Attach(device);
        if (frame && state->watching)
            state->Frame();
        RegisterPage(state);
    }
}
#endif
