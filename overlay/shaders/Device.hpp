#pragma once
#ifdef ASI_OVERLAY
#include "Catalog.hpp"
#include <algorithm>
#include <memory>
#if __has_include(<safetyhook.hpp>)
#include <safetyhook.hpp>
#endif

namespace asi_overlay::shaders
{
    // Include the device SDK header first. The two versions declare conflicting global types.
    template<class Owner, int Slot, class Device, class Result, class... Args>
    struct MethodHook
    {
        using Function = Result(STDMETHODCALLTYPE*)(Device*, Args...);
        struct Link
        {
            void** table;
            Function previous;
            Link* next;
        };
        static inline std::atomic<Link*> links{};
#if __has_include(<safetyhook.hpp>)
        static inline SafetyHookInline detour;
#endif

        static Function Previous(Device* device)
        {
            auto table = *reinterpret_cast<void***>(device);
            auto first = links.load();
            for (auto link = first; link; link = link->next)
                if (link->table == table)
                    return link->previous;
            // An unregistered device can reach a shared inline target or a clone of our table.
#if __has_include(<safetyhook.hpp>)
            if (detour)
                return detour.template original<Function>();
#endif
            return first->previous;
        }

        static Result STDMETHODCALLTYPE Invoke(Device* device, Args... args)
        {
            auto previous = Previous(device);
            return Owner::template Dispatch<Slot>(device, previous, args...);
        }

        static bool Install(void** table)
        {
            for (auto link = links.load(); link; link = link->next)
                if (link->table == table)
                    return true;
            auto slot = table + Slot;
            if (*slot == reinterpret_cast<void*>(&Invoke))
                return true;
            auto link = std::make_unique<Link>(table, reinterpret_cast<Function>(*slot), links.load());
#if __has_include(<safetyhook.hpp>)
            // Engines sometimes cache method pointers. Detour the first distinct implementation,
            // keeping per-table forwarding for other implementations and shared stubs.
            if constexpr (!Owner::Legacy && Slot != 2 && Slot != Owner::Present)
            {
                if (detour && detour.target_address() == uintptr_t(*slot))
                {
                    link->previous = detour.template original<Function>();
                    links.store(link.release());
                    return true;
                }
                if (!detour && std::count(table, table + 119, *slot) == 1)
                {
                    detour = safetyhook::create_inline(*slot, &Invoke, SafetyHookInline::StartDisabled);
                    if (detour)
                    {
                        link->previous = detour.template original<Function>();
                        auto published = link.release();
                        links.store(published);
                        if (detour.enable())
                            return true;
                        links.store(published->next);
                        link.reset(published);
                        detour.reset();
                    }
                }
            }
#endif
            DWORD protection{};
            if (!VirtualProtect(slot, sizeof(void*), PAGE_READWRITE, &protection))
                return false;
            // Publish the chain before any other thread can enter this thunk. Links live with the module.
            auto previous = *slot;
            link->previous = reinterpret_cast<Function>(previous);
            links.store(link.release());
            auto found = InterlockedCompareExchangePointer(slot, reinterpret_cast<void*>(&Invoke), previous);
            VirtualProtect(slot, sizeof(void*), protection, &protection);
            return found == previous;
        }
    };

    template<class Device, class Vertex, class Pixel>
    struct Capture : Catalog
    {
        static constexpr bool Legacy = std::is_same_v<Vertex, DWORD>;
        static constexpr int Present = Legacy ? 15 : 17;
        static constexpr int Draw = Legacy ? 70 : 81;
        static constexpr int CreateVS = Legacy ? 75 : 91;
        static constexpr int CreatePS = Legacy ? 87 : 106;
        static constexpr int Patch = Legacy ? 94 : 115;
        template<int Index, class... Args>
        using Hook = MethodHook<Capture, Index, Device, HRESULT, Args...>;
        using NewVertex = std::conditional_t<Legacy,
            Hook<CreateVS, const DWORD*, const DWORD*, DWORD*, DWORD>, Hook<CreateVS, const DWORD*, Vertex*>>;
        using NewPixel = Hook<CreatePS, const DWORD*, Pixel*>;
        using ReadVS = Hook<CreateVS + 2, Vertex*>;
        using ReadPS = Hook<CreatePS + 2, Pixel*>;
        using Indexed = std::conditional_t<Legacy,
            Hook<Draw + 1, D3DPRIMITIVETYPE, UINT, UINT, UINT, UINT>,
            Hook<Draw + 1, D3DPRIMITIVETYPE, INT, UINT, UINT, UINT, UINT>>;

        Device* device{};
        void** installed{};
        bool complete{ true };
        static inline std::mutex registryMutex;
        static inline std::unordered_map<Device*, std::shared_ptr<Capture>> devices;
        static inline std::atomic<bool> active{};

        static std::shared_ptr<Capture> Lookup(Device* d)
        {
            std::lock_guard lock(registryMutex);
            auto it = devices.find(d);
            return it == devices.end() ? nullptr : it->second;
        }

        static std::shared_ptr<Capture> Attach(Device* d, bool externalFrame = false)
        {
            std::lock_guard lock(registryMutex);
            auto& state = devices[d];
            auto table = *reinterpret_cast<void***>(d);
            if (state && state->installed == table)
                return state;
            if (!state)
                state = std::make_shared<Capture>();
            state->device = d;
            state->installed = table;
            state->complete = true;
            state->complete &= MethodHook<Capture, 2, Device, ULONG>::Install(table);
            if (!externalFrame)
                state->complete &= Hook<Present, const RECT*, const RECT*, HWND, const RGNDATA*>::Install(table);
            state->complete &= NewVertex::Install(table);
            state->complete &= NewPixel::Install(table);
            state->complete &= Hook<CreateVS + 1, Vertex>::Install(table);
            state->complete &= Hook<CreatePS + 1, Pixel>::Install(table);
            state->complete &= ReadVS::Install(table);
            state->complete &= ReadPS::Install(table);
            state->complete &= Hook<Draw, D3DPRIMITIVETYPE, UINT, UINT>::Install(table);
            state->complete &= Indexed::Install(table);
            state->complete &= Hook<Draw + 2, D3DPRIMITIVETYPE, UINT, const void*, UINT>::Install(table);
            state->complete &= Hook<Draw + 3, D3DPRIMITIVETYPE, UINT, UINT, UINT, const void*, D3DFORMAT, const void*, UINT>::Install(table);
            state->complete &= Hook<Patch, UINT, const float*, const D3DRECTPATCH_INFO*>::Install(table);
            state->complete &= Hook<Patch + 1, UINT, const float*, const D3DTRIPATCH_INFO*>::Install(table);
            if constexpr (Legacy)
            {
                state->complete &= Hook<78, DWORD>::Install(table);
                state->complete &= Hook<90, DWORD>::Install(table);
            }
            return state;
        }

        // A replacement can hold a reference to its device. Call while the host still owns it.
        static void Detach(Device* d)
        {
            auto state = Lookup(d);
            if (!state)
                return;
            std::lock_guard lock(state->mutex);
            for (auto& s : state->entries)
                state->Drop(s);
            std::lock_guard registryLock(registryMutex);
            devices.erase(d);
        }

        template<int I, class Function, class... Args>
        static auto Dispatch(Device* d, Function previous, Args... args)
        {
            if constexpr (I == 2)
            {
                auto count = previous(d);
                if (!count)
                {
                    std::lock_guard lock(registryMutex);
                    devices.erase(d);
                }
                return count;
            }
            else if constexpr (I == CreateVS || I == CreatePS)
            {
                auto result = previous(d, args...);
                if (SUCCEEDED(result))
                {
                    try
                    {
                        if (auto state = Lookup(d))
                            state->template Record<I == CreatePS>(args...);
                    }
                    catch (...)
                    {
                        // Recording must never invalidate a successful game creation.
                    }
                }
                return result;
            }
            else
            {
                if constexpr (Legacy && (I == 78 || I == 90))
                {
                    auto result = previous(d, args...);
                    if (SUCCEEDED(result))
                        if (auto state = Lookup(d))
                            state->Remove(I == 90, args...);
                    return result;
                }
                if (active.load(std::memory_order_relaxed))
                {
                    if (auto state = Lookup(d))
                    {
                        if constexpr (I == Present)
                            state->Frame();
                        else if constexpr (I == CreateVS + 1 || I == CreatePS + 1)
                            return state->template Bind<I == CreatePS + 1>(previous, args...);
                        else if constexpr (I == CreateVS + 2 || I == CreatePS + 2)
                            return state->template ReadBinding<I == CreatePS + 2>(previous, args...);
                        else if constexpr (I >= Draw && I < Draw + 4 || I == Patch || I == Patch + 1)
                        {
                            if (state->Skip())
                                return HRESULT(S_OK);
                        }
                    }
                }
                return previous(d, args...);
            }
        }

        template<class Read>
        static Code ReadCode(Read read)
        {
            using Size = std::conditional_t<Legacy, DWORD, UINT>;
            Size size{};
            if (FAILED(read(nullptr, &size)) || !size || size % 4 || size > 16 * 1024 * 1024)
                return {};
            Code data(size / 4);
            if (FAILED(read(data.data(), &size)))
                return {};
            return data;
        }

        template<bool PS, class Handle>
        void Record(const DWORD* function, Handle* out)
        {
            if (!function || !out || !*out)
                return;
            Code code;
            if constexpr (Legacy)
                code = ReadCode([&](void* data, DWORD* size) { return device->GetPixelShaderFunction(*out, data, size); });
            else
                code = ReadCode([&](void* data, UINT* size) { return (*out)->GetFunction(data, size); });
            Add(PS, uintptr_t(*out), std::move(code), {}, 0);
        }

        template<bool PS>
        void Record(const DWORD*, const DWORD* function, DWORD* out, DWORD usage)
        {
            if (!function || !out || !*out)
                return;
            auto code = ReadCode([&](void* data, DWORD* size) { return device->GetVertexShaderFunction(*out, data, size); });
            auto declaration = ReadCode([&](void* data, DWORD* size) { return device->GetVertexShaderDeclaration(*out, data, size); });
            Add(false, *out, std::move(code), std::move(declaration), usage);
        }

        void Add(bool pixel, uintptr_t key, Code code, Code declaration, DWORD usage)
        {
            if (code.empty())
                return;
            std::lock_guard lock(mutex);
            Remove(pixel, key);
            auto& s = entries.emplace_back();
            s.pixel = pixel;
            s.original = key;
            s.code = std::move(code);
            s.declaration = std::move(declaration);
            s.usage = usage;
            s.hash = Hash(std::as_bytes(std::span(s.code)));
            objects[pixel][key] = &s;
            Source source;
            if (overrides && source.Load(folder, s.hash))
                Apply(s, source);
        }

        void Remove(bool pixel, uintptr_t key)
        {
            std::lock_guard lock(mutex);
            if (auto s = Find(pixel, key))
            {
                s->deleted = true;
                Drop(*s);
                objects[pixel].erase(key);
            }
        }

        void Drop(Shader& s)
        {
            if (!s.replacement)
                return;
            // Do not leave an edited shader bound when the game caches its last Set call.
            if (!s.deleted)
            {
                if (s.pixel)
                    RestoreBinding<true, Pixel>(s);
                else
                    RestoreBinding<false, Vertex>(s);
            }
            if constexpr (Legacy)
            {
                if (s.pixel)
                    Hook<90, DWORD>::Previous(device)(device, DWORD(s.replacement));
                else
                    Hook<78, DWORD>::Previous(device)(device, DWORD(s.replacement));
            }
            else
                reinterpret_cast<IUnknown*>(s.replacement)->Release();
            if (s.replacement != s.original)
                objects[s.pixel].erase(s.replacement);
            s.replacement = 0;
            s.applied = {};
            s.retained.Reset();
        }

        bool Apply(Shader& s, const Source& source)
        {
            std::lock_guard lock(mutex);
            if (s.deleted || !complete)
            {
                s.message = "Shader or device hooks unavailable";
                return false;
            }
            auto code = Compile(source, s.code.front(), s.message);
            if (code.empty())
                return false;
            HRESULT hr{};
            uintptr_t key{};
            if (s.pixel)
            {
                Pixel shader{};
                hr = NewPixel::Previous(device)(device, code.data(), &shader);
                key = uintptr_t(shader);
            }
            else
            {
                Vertex shader{};
                auto create = NewVertex::Previous(device);
                if constexpr (Legacy)
                    hr = s.declaration.empty() ? E_FAIL : create(device, s.declaration.data(), code.data(), &shader, s.usage);
                else
                    hr = create(device, code.data(), &shader);
                key = uintptr_t(shader);
            }
            if (FAILED(hr) || !key)
            {
                s.message = std::format("Device rejected shader ({:08X})", unsigned(hr));
                return false;
            }
            Drop(s);
            s.replacement = key;
            objects[s.pixel][key] = &s;
            s.applied = source;
            active = true;
            if (s.message.empty())
                s.message = "Applied";
            return true;
        }

        // A wrapper may hand us a device with already populated state, or exchange its table on Reset.
        template<bool PS, class Handle>
        Shader* Resolve(Handle handle)
        {
            if (!handle)
                return nullptr;
            auto s = Find(PS, uintptr_t(handle));
            if constexpr (!Legacy)
            {
                if (!s)
                {
                    auto code = ReadCode([&](void* data, UINT* size) { return handle->GetFunction(data, size); });
                    Add(PS, uintptr_t(handle), std::move(code), {}, 0);
                    s = Find(PS, uintptr_t(handle));
                }
            }
            return s;
        }

        template<bool PS, class Handle>
        void RestoreBinding(Shader& s)
        {
            using Read = std::conditional_t<PS, ReadPS, ReadVS>;
            Handle current{};
            if (SUCCEEDED(Read::Previous(device)(device, &current)))
            {
                if (uintptr_t(current) == s.replacement && (Legacy || s.retained))
                    Hook<(PS ? CreatePS : CreateVS) + 1, Handle>::Previous(device)(device, Handle(s.original));
                if constexpr (!Legacy)
                    if (current)
                        current->Release();
            }
        }

        template<bool PS, class Function, class Handle>
        HRESULT ReadBinding(Function previous, Handle* handle)
        {
            std::lock_guard lock(mutex);
            auto result = previous(device, handle);
            if (SUCCEEDED(result) && handle && *handle)
            {
                auto s = Find(PS, uintptr_t(*handle));
                if (s && uintptr_t(*handle) == s->replacement)
                {
                    if constexpr (!Legacy)
                    {
                        if (!s->retained)
                            return result;
                        s->retained->AddRef();
                        (*handle)->Release();
                    }
                    *handle = Handle(s->original);
                }
            }
            return result;
        }

        template<bool PS, class Function, class Handle>
        HRESULT Bind(Function previous, Handle handle)
        {
            std::lock_guard lock(mutex);
            auto s = Resolve<PS>(handle);
            auto target = s && s->replacement ? Handle(s->replacement) : handle;
            // The replacement owns the binding. Keep the original alive for getters and revert.
            if constexpr (!Legacy)
                if (target != handle && !s->retained)
                    s->retained = handle;
            auto result = previous(device, target);
            if (SUCCEEDED(result))
                bound[PS] = s;
            return result;
        }

        Shader* bound[2]{};

        template<bool PS, class Handle>
        void Observe(Handle handle)
        {
            auto s = Resolve<PS>(handle);
            bound[PS] = s;
            if (!s || s->deleted)
                return;
            // Some conversion layers cache D3D8 handles across ApplyStateBlock. Never force a bind
            // from those getters, since the underlying device may already be back in fixed function.
            if constexpr (!Legacy)
                if (s->replacement && uintptr_t(handle) == s->original)
                    Bind<PS>(Hook<(PS ? CreatePS : CreateVS) + 1, Handle>::Previous(device), handle);
            ++s->draws;
            if (s == selected && s->draws == 1)
            {
                for (auto& [reg, value] : s->constants)
                {
                    if constexpr (Legacy && PS)
                        device->GetPixelShaderConstant(reg, value.data(), 1);
                    else if constexpr (Legacy)
                        device->GetVertexShaderConstant(reg, value.data(), 1);
                    else if constexpr (PS)
                        device->GetPixelShaderConstantF(reg, value.data(), 1);
                    else
                        device->GetVertexShaderConstantF(reg, value.data(), 1);
                }
            }
        }

        bool Skip()
        {
            if (!watching || !complete)
                return false;
            std::lock_guard lock(mutex);
            // A state block can restore bindings without calling either setter.
            Vertex vs{};
            Pixel ps{};
            if (SUCCEEDED(ReadVS::Previous(device)(device, &vs)))
                Observe<false>(vs);
            if (SUCCEEDED(ReadPS::Previous(device)(device, &ps)))
                Observe<true>(ps);
            if constexpr (!Legacy)
            {
                if (vs)
                    vs->Release();
                if (ps)
                    ps->Release();
            }
            return (bound[0] && bound[0]->hidden) || (bound[1] && bound[1]->hidden);
        }
    };
}
#endif
