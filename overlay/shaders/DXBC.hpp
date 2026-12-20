#pragma once
#ifdef ASI_OVERLAY
#include "Catalog.hpp"
#include <d3d11shader.h>
#include <functional>

namespace asi_overlay::shaders
{
    // Stripped programs still have a version token in the instruction chunk.
    inline std::string DXBCProfile(const Code& code)
    {
        if (code.size() < 8 || code[0] != 0x43425844 || code[7] > code.size() - 8)
            return {};
        for (size_t i = 0; i < code[7]; ++i)
        {
            auto offset = code[8 + i] / 4;
            if (offset > code.size() - 3 || (code[offset] != 0x52444853 && code[offset] != 0x58454853))
                continue;
            auto token = code[offset + 2];
            constexpr const char* names[]{ "ps", "vs", "gs", "hs", "ds", "cs" };
            if ((token >> 16) < std::size(names))
                return std::format("{}_{}_{}", names[token >> 16], (token >> 4) & 15, token & 15);
        }
        return {};
    }

    inline Microsoft::WRL::ComPtr<ID3D11ShaderReflection> Reflect(const Code& code)
    {
        static auto reflect = reinterpret_cast<decltype(&D3DReflect)>(Compiler() ? GetProcAddress(Compiler(), "D3DReflect") : nullptr);
        Microsoft::WRL::ComPtr<ID3D11ShaderReflection> shader;
        if (reflect)
            reflect(code.data(), code.size() * 4, IID_PPV_ARGS(&shader));
        return shader;
    }

    // An edit may omit inputs. Its remaining inputs must still read the same upstream registers.
    inline bool Compatible(const Code& original, const Code& edit)
    {
        auto before = Reflect(original);
        auto after = Reflect(edit);
        D3D11_SHADER_DESC a{}, b{};
        if (!before || !after || FAILED(before->GetDesc(&a)) || FAILED(after->GetDesc(&b)))
            return true;
        if (before->GetNumInterfaceSlots() != after->GetNumInterfaceSlots())
            return false;
        auto contains = [](auto* provider, UINT count, auto* consumer, UINT required, auto parameter)
        {
            for (UINT i = 0; i < required; ++i)
            {
                D3D11_SIGNATURE_PARAMETER_DESC input{};
                if (FAILED((consumer->*parameter)(i, &input)))
                    return false;
                bool found{};
                for (UINT j = 0; j < count; ++j)
                {
                    D3D11_SIGNATURE_PARAMETER_DESC output{};
                    if (SUCCEEDED((provider->*parameter)(j, &output)) && output.Register == input.Register &&
                        output.Stream == input.Stream && output.ComponentType == input.ComponentType &&
                        output.SemanticIndex == input.SemanticIndex && !_stricmp(output.SemanticName, input.SemanticName) &&
                        (output.Mask & input.Mask) == input.Mask)
                    {
                        found = true;
                        break;
                    }
                }
                if (!found)
                    return false;
            }
            return true;
        };
        return contains(before.Get(), a.InputParameters, after.Get(), b.InputParameters, &ID3D11ShaderReflection::GetInputParameterDesc) &&
            contains(after.Get(), b.OutputParameters, before.Get(), a.OutputParameters, &ID3D11ShaderReflection::GetOutputParameterDesc);
    }

    inline std::string BufferLayout(const Code& code)
    {
        auto shader = Reflect(code);
        D3D11_SHADER_DESC desc{};
        if (!shader || FAILED(shader->GetDesc(&desc)))
            return "Reflection unavailable";
        std::string result;
        for (UINT i = 0; i < desc.BoundResources; ++i)
        {
            D3D11_SHADER_INPUT_BIND_DESC resource{};
            if (FAILED(shader->GetResourceBindingDesc(i, &resource)) || resource.Type != D3D_SIT_CBUFFER)
                continue;
            auto buffer = shader->GetConstantBufferByName(resource.Name);
            D3D11_SHADER_BUFFER_DESC info{};
            if (!buffer || FAILED(buffer->GetDesc(&info)))
                continue;
            result += std::format("b{}  {}  ({} bytes)\n", resource.BindPoint, resource.Name, info.Size);
            for (UINT j = 0; j < info.Variables; ++j)
            {
                D3D11_SHADER_VARIABLE_DESC field{};
                if (SUCCEEDED(buffer->GetVariableByIndex(j)->GetDesc(&field)))
                    result += std::format("    +{}  {}  ({} bytes)\n", field.StartOffset, field.Name, field.Size);
            }
        }
        return result.empty() ? "No reflected constant buffers" : result;
    }

    inline Code CompileDXBC(const Source& source, const std::string& profile, std::string& message)
    {
        static auto compile = reinterpret_cast<decltype(&D3DCompile)>(Compiler() ? GetProcAddress(Compiler(), "D3DCompile") : nullptr);
        Blob output, errors;
        if (!source.hlsl || !compile || profile.empty())
        {
            message = "Expected HLSL, a known profile and the system shader compiler.";
            return {};
        }
        auto hr = compile(source.text.data(), source.text.size(), nullptr, nullptr, nullptr, "main", profile.c_str(),
            D3DCOMPILE_ENABLE_STRICTNESS, 0, &output, &errors);
        message = Text(errors.Get());
        if (FAILED(hr))
        {
            if (message.empty())
                message = std::format("Compile failed ({:08X})", unsigned(hr));
            return {};
        }
        auto words = static_cast<const DWORD*>(output->GetBufferPointer());
        return { words, words + output->GetBufferSize() / 4 };
    }

    template<class Owner>
    struct RuntimeTable : IUnknown
    {
        std::atomic<ULONG> references{ 1 };
        std::weak_ptr<Owner> owner;
        void** runtime{};
        std::vector<void*> table;

        virtual ~RuntimeTable() = default;

        HRESULT STDMETHODCALLTYPE QueryInterface(REFIID id, void** out) override
        {
            if (!out)
                return E_POINTER;
            *out = nullptr;
            if (id != __uuidof(IUnknown))
                return E_NOINTERFACE;
            *out = this;
            AddRef();
            return S_OK;
        }

        ULONG STDMETHODCALLTYPE AddRef() override { return ++references; }

        ULONG STDMETHODCALLTYPE Release() override
        {
            auto count = --references;
            if (!count)
                delete this;
            return count;
        }
    };

    template<class Record, class Object>
    Microsoft::WRL::ComPtr<Record> ReadTable(Object* object, const GUID& key)
    {
        Microsoft::WRL::ComPtr<Record> result;
        UINT size = sizeof(Record*);
        if (object)
            object->GetPrivateData(key, &size, result.GetAddressOf());
        return result;
    }

    // The runtime rewrites its draw slots when switching command buffers. Forward through
    // the live table while keeping the interceptors on a separate per-context table.
    template<class Owner, int Slot, class Context, class R, class... Args>
    struct TableHook
    {
        using Function = R(STDMETHODCALLTYPE*)(Context*, Args...);

        static Function Previous(Context* context)
        {
            return reinterpret_cast<Function>(Owner::Read(context)->runtime[Slot]);
        }

        static R STDMETHODCALLTYPE Invoke(Context* context, Args... args)
        {
            auto record = Owner::Read(context);
            auto previous = reinterpret_cast<Function>(record->runtime[Slot]);
            return Owner::template Dispatch<Slot>(record.Get(), context, previous, args...);
        }

        static bool Install(void** table)
        {
            table[Slot] = reinterpret_cast<void*>(&Invoke);
            return true;
        }
    };

    struct DXBCCatalog : Catalog
    {
        template<class T> using Ptr = Microsoft::WRL::ComPtr<T>;
        static constexpr bool Legacy = false, InlineHooks = false;
        static constexpr int Present = -1;
        static inline std::atomic<bool> active{};

        struct Program
        {
            Ptr<IUnknown> original;
            std::function<HRESULT(const Code&, Ptr<IUnknown>&)> create;
        };

        bool complete{ true };
        std::unordered_map<uintptr_t, Shader*> shaders;
        std::unordered_map<Shader*, Program> programs;

        virtual ~DXBCCatalog() = default;
        virtual void RefreshBindings() = 0;

        void Replace(Shader& s, Ptr<IUnknown> replacement, bool refresh = true)
        {
            s.retained = std::move(replacement);
            s.replacement = uintptr_t(s.retained.Get());
            if (refresh)
                RefreshBindings();
        }

        void Drop(Shader& s)
        {
            Replace(s, {});
            s.applied = {};
            s.hidden = false;
            s.message.clear();
        }

        bool Apply(Shader& s, const Source& source, bool refresh = true)
        {
            auto code = CompileDXBC(source, s.profile, s.message);
            if (code.empty())
                return false;
            if (!Compatible(s.code, code))
            {
                s.message = "Incompatible input, output or class interface. Check the original disassembly.";
                return false;
            }
            Ptr<IUnknown> replacement;
            auto hr = programs.at(&s).create(code, replacement);
            if (FAILED(hr) || !replacement)
            {
                s.message = std::format("Shader creation failed ({:08X})", unsigned(hr));
                return false;
            }
            Replace(s, std::move(replacement), refresh);
            s.applied = source;
            if (s.message.empty())
                s.message = "Applied";
            return true;
        }

        template<class T, class Factory>
        void Record(const void* data, SIZE_T size, T** out, Factory create)
        {
            if (!out || !*out || !data || !size || size % 4)
                return;
            std::lock_guard lock(mutex);
            auto address = uintptr_t(*out);
            if (shaders.contains(address))
                return;
            Code code(size / 4);
            memcpy(code.data(), data, size);
            auto profile = DXBCProfile(code);
            if (profile.empty())
                return;
            auto& s = entries.emplace_back();
            s.original = address;
            s.profile = std::move(profile);
            s.pixel = s.profile.starts_with("ps");
            s.code = std::move(code);
            s.hash = Hash(std::as_bytes(std::span(s.code)));
            shaders.emplace(address, &s);
            programs.emplace(&s, Program{ *out, std::move(create) });
            Source source;
            if (overrides && source.Load(folder, s.hash))
                Apply(s, source, false);
        }
    };

    // The overlay creates its own shaders lazily the first time it opens.
    struct OverlayPass
    {
        static inline thread_local bool drawing{};
        bool previous{ drawing };
        OverlayPass()
        {
            drawing = true;
        }

        ~OverlayPass()
        {
            drawing = previous;
        }
    };
}
#endif
