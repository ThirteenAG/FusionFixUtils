#pragma once
#ifdef ASI_OVERLAY
#include "Catalog.hpp"
#include <algorithm>
#include <memory>
#include <utility>
#if __has_include(<safetyhook.hpp>)
#include <safetyhook.hpp>
#endif

namespace asi_overlay::shaders
{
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
        static inline thread_local Device* forwarding = nullptr; // the device whose previous function runs now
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

        static Result STDMETHODCALLTYPE Forward(Device* device, Args... args)
        {
            struct Scope
            {
                Device* outer;
                ~Scope() { forwarding = outer; }
            } scope{ std::exchange(forwarding, device) };
            return Previous(device)(device, args...);
        }

        static Result STDMETHODCALLTYPE Invoke(Device* device, Args... args)
        {
#if __has_include(<safetyhook.hpp>)
            // Another module's hook in the device's table ends in the implementation we detoured:
            // looking up the table's link again would call that hook again.
            if (detour && forwarding == device)
                return detour.template original<Function>()(device, args...);
#endif
            return Owner::template Dispatch<Slot>(device, &Forward, args...);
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
            if constexpr (Owner::InlineHooks && Slot != 2 && Slot != Owner::Present)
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

}
#endif
