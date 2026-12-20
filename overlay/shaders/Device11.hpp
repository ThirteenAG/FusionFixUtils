#pragma once
#ifdef ASI_OVERLAY
#include <d3d11_3.h>
#include "DXBC.hpp"
#include "MethodHook.hpp"
#include "Editor.hpp"
#include <tuple>

namespace asi_overlay::shaders
{
    struct Capture11 : DXBCCatalog, std::enable_shared_from_this<Capture11>
    {
        using Device = ID3D11Device;
        using Context = ID3D11DeviceContext;
        using Instance = ID3D11ClassInstance;
        using Linkage = ID3D11ClassLinkage;
        static inline std::mutex registryMutex;
        static inline std::unordered_map<Device*, std::shared_ptr<Capture11>> devices;

        struct Binding
        {
            Shader* shader{};
            uintptr_t actual{};
        };

        // Let the context or command list own its recording, including when addresses are reused.
        struct Recording : RuntimeTable<Capture11>
        {
            bool deferred{};
            std::array<Binding, 6> bindings{};
            std::unordered_map<Shader*, unsigned> draws;
        };

        static constexpr GUID key{ 0xd839f551, 0x11a3, 0x46fe, { 0x82, 0x46, 0xe9, 0x87, 0x66, 0x34, 0xa2, 0xf1 } };
        static Ptr<Recording> Read(ID3D11DeviceChild* child)
        {
            return ReadTable<Recording>(child, key);
        }

        Ptr<Device> device;
        Ptr<Context> immediate;

        template<int Slot, class R, class... Args>
        using ContextHook = TableHook<Capture11, Slot, Context, R, Args...>;

        template<int Slot, class D, class R, class... Args>
        static auto Method(R(STDMETHODCALLTYPE D::*)(Args...))
        {
            if constexpr (std::is_same_v<D, Context>)
                return ContextHook<Slot, R, Args...>{};
            else
                return MethodHook<Capture11, Slot, D, R, Args...>{};
        }

        template<int Slot, auto Member>
        using Hook = decltype(Method<Slot>(Member));

        template<class T, int Create, int Set, int Get, int Index>
        struct Stage
        {
            using New = MethodHook<Capture11, Create, Device, HRESULT, const void*, SIZE_T, Linkage*, T**>;
            using Write = ContextHook<Set, void, T*, Instance* const*, UINT>;
            using ReadBack = ContextHook<Get, void, T**, Instance**, UINT*>;

            static void Refresh(Context* context, Binding& binding)
            {
                auto s = binding.shader;
                if (!s)
                    return;
                auto desired = s->replacement ? s->replacement : s->original;
                if (desired == binding.actual)
                    return;
                Instance* instances[D3D11_SHADER_MAX_INTERFACES]{};
                UINT count = UINT(std::size(instances));
                Ptr<T> current;
                ReadBack::Previous(context)(context, &current, instances, &count);
                if (uintptr_t(current.Get()) == binding.actual)
                {
                    Write::Previous(context)(context, reinterpret_cast<T*>(desired), instances, count);
                    binding.actual = desired;
                }
                else
                    binding = {};
                for (UINT i = 0; i < count; ++i)
                    if (instances[i])
                        instances[i]->Release();
            }

            static constexpr int index = Index;
            static constexpr int setter = Set, getter = Get;
        };

        using PS = Stage<ID3D11PixelShader, 15, 9, 74, 0>;
        using VS = Stage<ID3D11VertexShader, 12, 11, 76, 1>;
        using GS = Stage<ID3D11GeometryShader, 13, 23, 82, 2>;
        using HS = Stage<ID3D11HullShader, 16, 60, 98, 3>;
        using DS = Stage<ID3D11DomainShader, 17, 64, 102, 4>;
        using CS = Stage<ID3D11ComputeShader, 18, 69, 107, 5>;
        using Stream = Hook<14, &Device::CreateGeometryShaderWithStreamOutput>;

        static void Refresh(Context* context, Recording& recording)
        {
            auto& b = recording.bindings;
            PS::Refresh(context, b[0]);
            VS::Refresh(context, b[1]);
            GS::Refresh(context, b[2]);
            HS::Refresh(context, b[3]);
            DS::Refresh(context, b[4]);
            CS::Refresh(context, b[5]);
        }

        void RefreshBindings() override
        {
            if (auto recording = Read(immediate.Get()))
                Refresh(immediate.Get(), *recording.Get());
        }

        template<class T, class Fn>
        void Created(Fn previous, const void* data, SIZE_T size, Linkage* linkage, T** out)
        {
            Record(data, size, out, [this, previous, link = Ptr<Linkage>(linkage)](const Code& code, Ptr<IUnknown>& result)
            {
                Ptr<T> shader;
                auto hr = previous(device.Get(), code.data(), code.size() * 4, link.Get(), &shader);
                result = shader;
                return hr;
            });
        }

        void Created(Stream::Function previous, const void* data, SIZE_T size, const D3D11_SO_DECLARATION_ENTRY* decl,
            UINT count, const UINT* strides, UINT buffers, UINT raster, Linkage* linkage, ID3D11GeometryShader** out)
        {
            std::vector<D3D11_SO_DECLARATION_ENTRY> entriesSO;
            std::vector<std::string> names;
            std::vector<UINT> sizes;
            if (buffers)
                sizes.assign(strides, strides + buffers);
            for (UINT i = 0; i < count; ++i)
            {
                entriesSO.push_back(decl[i]);
                names.emplace_back(decl[i].SemanticName ? decl[i].SemanticName : "");
            }
            Record(data, size, out, [=, this, link = Ptr<Linkage>(linkage)](const Code& code, Ptr<IUnknown>& result) mutable
            {
                for (UINT i = 0; i < count; ++i)
                    entriesSO[i].SemanticName = names[i].empty() ? nullptr : names[i].c_str();
                Ptr<ID3D11GeometryShader> shader;
                auto hr = previous(device.Get(), code.data(), code.size() * 4, entriesSO.data(), count, sizes.data(),
                    buffers, raster, link.Get(), &shader);
                result = shader;
                return hr;
            });
        }

        template<int Slot, class D, class Fn, class... Args>
        static HRESULT Dispatch(D* d, Fn previous, Args... args)
        {
            auto hr = previous(d, args...);
            if (SUCCEEDED(hr) && !OverlayPass::drawing)
            {
                std::shared_ptr<Capture11> state;
                {
                    std::lock_guard lock(registryMutex);
                    if (auto it = devices.find(d); it != devices.end())
                        state = it->second;
                }
                if (state)
                {
                    if constexpr (Slot == 27 || Slot == 44 || Slot == 51 || Slot == 62)
                    {
                        auto out = std::get<1>(std::tie(args...));
                        if (out && *out)
                            state->Install(*out, true);
                    }
                    else
                        state->Created(previous, args...);
                }
            }
            return hr;
        }

        template<int Slot, class S, class... Rest>
        static constexpr int StageIndex()
        {
            if constexpr (Slot == S::setter || Slot == S::getter)
                return S::index;
            else if constexpr (sizeof...(Rest))
                return StageIndex<Slot, Rest...>();
            else
                return -1;
        }

        template<int Slot, class Fn, class... Args>
        static auto Dispatch(Recording* record, Context* context, Fn previous, Args... args)
        {
            auto state = record->owner.lock();
            if (!state)
                return previous(context, args...);
            std::unique_lock lock(state->mutex);
            auto params = std::tie(args...);
            constexpr int index = StageIndex<Slot, PS, VS, GS, HS, DS, CS>();
            if constexpr (Slot == 114)
            {
                auto hr = previous(context, args...);
                if (SUCCEEDED(hr))
                {
                    auto out = std::get<1>(params);
                    if (out && *out)
                    {
                        Ptr<Recording> list;
                        list.Attach(new Recording);
                        list->owner = state;
                        list->draws.swap(record->draws);
                        state->complete &= SUCCEEDED((*out)->SetPrivateDataInterface(key, list.Get()));
                    }
                    record->draws.clear();
                    if (!std::get<0>(params))
                        record->bindings = {};
                }
                return hr;
            }
            else if constexpr (Slot == 58)
            {
                auto list = Read(std::get<0>(params));
                if (list && list->owner.lock() == state && state->watching)
                    for (auto [shader, count] : list->draws)
                        shader->draws += count;
                if (!std::get<1>(params))
                    record->bindings = {};
            }
            else if constexpr (Slot == 110)
                record->bindings = {};
            else if constexpr (index >= 0 && Slot < PS::getter)
            {
                auto& shader = std::get<0>(params);
                auto it = state->shaders.find(uintptr_t(shader));
                auto s = it == state->shaders.end() ? nullptr : it->second;
                if (s && s->replacement)
                    shader = reinterpret_cast<std::remove_reference_t<decltype(shader)>>(s->replacement);
                record->bindings[index] = { s, uintptr_t(shader) };
            }
            else if constexpr (index >= 0)
            {
                previous(context, args...);
                auto out = std::get<0>(params);
                auto& b = record->bindings[index];
                if (out && *out && b.shader && uintptr_t(*out) == b.actual && b.actual != b.shader->original)
                {
                    (*out)->Release();
                    *out = reinterpret_cast<std::remove_reference_t<decltype(*out)>>(b.shader->original);
                    (*out)->AddRef();
                }
                return;
            }
            else
            {
                if (record->deferred)
                    Refresh(context, *record);
                constexpr bool compute = Slot == 41 || Slot == 42;
                bool hidden{};
                for (int i = compute ? 5 : 0; i < (compute ? 6 : 5); ++i)
                {
                    if (auto s = record->bindings[i].shader)
                    {
                        if (record->deferred)
                            ++record->draws[s];
                        else if (state->watching)
                            ++s->draws;
                        hidden |= s->hidden;
                    }
                }
                if (hidden)
                    return;
            }
            lock.unlock();
            if constexpr (Slot != 114)
                previous(context, args...);
        }

        template<class T>
        static bool SameInterface(Context* context)
        {
            Ptr<T> version;
            return SUCCEEDED(context->QueryInterface(IID_PPV_ARGS(&version))) && version.Get() == context;
        }

        void Install(Context* context, bool deferred)
        {
            std::lock_guard lock(mutex);
            auto& current = *reinterpret_cast<void***>(context);
            if (auto existing = Read(context))
            {
                existing->owner = shared_from_this();
                existing->bindings = {};
                existing->draws.clear();
                return;
            }
            Ptr<Recording> recording;
            recording.Attach(new Recording);
            recording->owner = shared_from_this();
            recording->deferred = deferred;
            recording->runtime = current;
            int slots = SameInterface<ID3D11DeviceContext4>(context) ? 149 :
                SameInterface<ID3D11DeviceContext3>(context) ? 147 :
                SameInterface<ID3D11DeviceContext2>(context) ? 144 :
                SameInterface<ID3D11DeviceContext1>(context) ? 134 : 115;
            recording->table.assign(current, current + slots);
            auto table = recording->table.data();
            auto stage = [&]<class S>(S)
            {
                complete &= S::Write::Install(table);
                complete &= S::ReadBack::Install(table);
            };
            stage(PS{});
            stage(VS{});
            stage(GS{});
            stage(HS{});
            stage(DS{});
            stage(CS{});
            complete &= Hook<12, &Context::DrawIndexed>::Install(table);
            complete &= Hook<13, &Context::Draw>::Install(table);
            complete &= Hook<20, &Context::DrawIndexedInstanced>::Install(table);
            complete &= Hook<21, &Context::DrawInstanced>::Install(table);
            complete &= Hook<38, &Context::DrawAuto>::Install(table);
            complete &= Hook<39, &Context::DrawIndexedInstancedIndirect>::Install(table);
            complete &= Hook<40, &Context::DrawInstancedIndirect>::Install(table);
            complete &= Hook<41, &Context::Dispatch>::Install(table);
            complete &= Hook<42, &Context::DispatchIndirect>::Install(table);
            complete &= Hook<58, &Context::ExecuteCommandList>::Install(table);
            complete &= Hook<110, &Context::ClearState>::Install(table);
            complete &= Hook<114, &Context::FinishCommandList>::Install(table);
            if (SUCCEEDED(context->SetPrivateDataInterface(key, recording.Get())))
                InterlockedExchangePointer(reinterpret_cast<void**>(&current), table);
            else
                complete = false;
        }

        template<class Version, int Slot, auto Create>
        void InstallDeferred()
        {
            Ptr<Version> version;
            if (SUCCEEDED(device.As(&version)) && version.Get() == device.Get())
                complete &= Hook<Slot, Create>::Install(*reinterpret_cast<void***>(version.Get()));
        }

        static std::shared_ptr<Capture11> Attach(Device* d)
        {
            std::lock_guard lock(registryMutex);
            auto& state = devices[d];
            if (state)
                return state;
            state = std::make_shared<Capture11>();
            state->device = d;
            d->GetImmediateContext(&state->immediate);
            state->Install(state->immediate.Get(), false);
            auto table = *reinterpret_cast<void***>(d);
            state->complete &= PS::New::Install(table);
            state->complete &= VS::New::Install(table);
            state->complete &= GS::New::Install(table);
            state->complete &= HS::New::Install(table);
            state->complete &= DS::New::Install(table);
            state->complete &= CS::New::Install(table);
            state->complete &= Stream::Install(table);
            state->complete &= Hook<27, &Device::CreateDeferredContext>::Install(table);
            state->InstallDeferred<ID3D11Device1, 44, &ID3D11Device1::CreateDeferredContext1>();
            state->InstallDeferred<ID3D11Device2, 51, &ID3D11Device2::CreateDeferredContext2>();
            state->InstallDeferred<ID3D11Device3, 62, &ID3D11Device3::CreateDeferredContext3>();
            return state;
        }

        static void Detach(Device* d)
        {
            std::shared_ptr<Capture11> state;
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
            if (auto record = Read(state->immediate.Get()))
                record->owner.reset();
        }
    };

    inline void Attach11(ID3D11Device* device, bool frame = false)
    {
        if (!device)
            return;
        auto state = Capture11::Attach(device);
        if (frame && state->watching)
            state->Frame();
        RegisterPage(state);
    }

    inline void Attach11(IDXGISwapChain* chain, bool frame = false)
    {
        Microsoft::WRL::ComPtr<ID3D11Device> device;
        if (chain && SUCCEEDED(chain->GetDevice(IID_PPV_ARGS(&device))))
            Attach11(device.Get(), frame);
    }
}
#endif
