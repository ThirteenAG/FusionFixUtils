#pragma once
#ifdef ASI_OVERLAY
#include <windows.h>
#include <d3dcompiler.h>
#include <wrl/client.h>
#include <filesystem>
#include <fstream>
#include <format>
#include <span>
#include <vector>
#include <string>

namespace asi_overlay::shaders
{
    namespace fs = std::filesystem;
    using Code = std::vector<DWORD>;

    inline std::string Hash(std::span<const std::byte> bytes)
    {
        uint32_t crc{ 0xffffffff };
        for (auto b : bytes)
        {
            crc ^= std::to_integer<uint8_t>(b);
            for (int bit = 0; bit < 8; ++bit)
                crc = (crc >> 1) ^ ((crc & 1) ? 0xedb88320u : 0u);
        }
        return std::format("{:08X}", ~crc);
    }

    inline fs::path Folder()
    {
        wchar_t path[32768]{};
        if (!GetModuleFileNameW(nullptr, path, DWORD(std::size(path))))
            return {};
        return fs::path(path).parent_path() / L"FusionFixShaders";
    }

    struct Source
    {
        static constexpr size_t Limit{ 1024 * 1024 };
        std::string text;
        bool hlsl{};

        bool Load(const fs::path& folder, const std::string& hash)
        {
            std::error_code error;
            auto modified = [&](const char* suffix)
            {
                return fs::last_write_time(folder / (hash + suffix), error);
            };
            bool highFirst = modified(".hlsl") >= modified(".asm");
            for (bool high : { highFirst, !highFirst })
            {
                std::ifstream in(folder / (hash + (high ? ".hlsl" : ".asm")), std::ios::binary | std::ios::ate);
                if (!in)
                    continue;
                auto size = in.tellg();
                if (size <= 0 || size > std::streamoff(Limit))
                    return false;
                std::string data(size_t(size), '\0');
                if (!in.seekg(0).read(data.data(), size) || data.find('\0') != std::string::npos)
                    return false;
                text = std::move(data);
                hlsl = high;
                return true;
            }
            return false;
        }

        bool Save(const fs::path& folder, const std::string& hash) const
        {
            std::error_code error;
            if (text.empty() || text.size() > Limit || folder.empty())
                return false;
            fs::create_directories(folder, error);
            if (error)
                return false;
            auto path = folder / (hash + (hlsl ? ".hlsl" : ".asm"));
            auto temp = path;
            temp += L".tmp";
            std::ofstream out(temp, std::ios::binary);
            out.write(text.data(), text.size());
            out.close();
            return out && MoveFileExW(temp.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING);
        }
    };

    inline std::string Profile(DWORD version)
    {
        return std::format("{}_{}_{}", version >> 16 == 0xffff ? "ps" : "vs", (version >> 8) & 255, version & 255);
    }

    inline HMODULE Compiler()
    {
        static auto module = LoadLibraryExW(L"d3dcompiler_47.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
        return module;
    }

    using Blob = Microsoft::WRL::ComPtr<ID3DBlob>;

    inline std::string Text(ID3DBlob* blob)
    {
        if (!blob)
            return {};
        std::string result(static_cast<char*>(blob->GetBufferPointer()), blob->GetBufferSize());
        while (!result.empty() && result.back() == '\0')
            result.pop_back();
        return result;
    }

    inline std::string Disassemble(const Code& code)
    {
        static auto disassemble = reinterpret_cast<decltype(&D3DDisassemble)>(Compiler() ? GetProcAddress(Compiler(), "D3DDisassemble") : nullptr);
        Blob output;
        if (disassemble && SUCCEEDED(disassemble(code.data(), code.size() * sizeof(DWORD), 0, nullptr, &output)))
            return Text(output.Get());
        return "// Disassembly unavailable. Check the system shader compiler.";
    }

    // The legacy utility buffer reports a 32-bit length even on 64-bit systems.
    struct LegacyBuffer : IUnknown
    {
        virtual void* STDMETHODCALLTYPE GetBufferPointer() = 0;
        virtual DWORD STDMETHODCALLTYPE GetBufferSize() = 0;
    };

    inline Code AssembleLegacy(const std::string& text, DWORD version)
    {
        using Assemble = HRESULT(WINAPI*)(LPCSTR, UINT, const void*, void*, DWORD, LegacyBuffer**, LegacyBuffer**);
        static auto assemble = []() -> Assemble
        {
            for (int i = 43; i >= 24; --i)
            {
                auto name = std::format(L"d3dx9_{}.dll", i);
                if (auto module = LoadLibraryExW(name.c_str(), nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32))
                    if (auto proc = GetProcAddress(module, "D3DXAssembleShader"))
                        return reinterpret_cast<Assemble>(proc);
            }
            return nullptr;
        }();
        // D3D8 supplies vertex inputs via a separate declaration. Validate against that on creation.
        Microsoft::WRL::ComPtr<LegacyBuffer> result;
        if (assemble && SUCCEEDED(assemble(text.data(), UINT(text.size()), nullptr, nullptr,
            version == 0xfffe0101 ? D3DCOMPILE_SKIP_VALIDATION : 0, &result, nullptr)) && result)
        {
            auto words = static_cast<const DWORD*>(result->GetBufferPointer());
            if (result->GetBufferSize() >= 8 && words[0] == version)
                return { words, words + result->GetBufferSize() / 4 };
        }
        return {};
    }

    inline Code Compile(const Source& source, DWORD version, std::string& message)
    {
        message.clear();
        if (!source.hlsl && ((version >> 8) & 255) == 1)
        {
            auto legacy = AssembleLegacy(source.text, version);
            if (!legacy.empty())
                return legacy;
        }
        using Assemble = HRESULT(WINAPI*)(LPCVOID, SIZE_T, LPCSTR, const D3D_SHADER_MACRO*, ID3DInclude*, UINT, ID3DBlob**, ID3DBlob**);
        static auto assemble = reinterpret_cast<Assemble>(Compiler() ? GetProcAddress(Compiler(), "D3DAssemble") : nullptr);
        static auto compile = reinterpret_cast<decltype(&D3DCompile)>(Compiler() ? GetProcAddress(Compiler(), "D3DCompile") : nullptr);
        Blob output, errors;
        HRESULT hr{ E_NOTIMPL };
        if (source.hlsl && compile)
            hr = compile(source.text.data(), source.text.size(), nullptr, nullptr, nullptr, "main", Profile(version).c_str(),
                D3DCOMPILE_ENABLE_BACKWARDS_COMPATIBILITY, 0, &output, &errors);
        else if (!source.hlsl && assemble)
            hr = assemble(source.text.data(), source.text.size(), nullptr, nullptr, nullptr, version == 0xfffe0101 ? D3DCOMPILE_SKIP_VALIDATION : 0, &output, &errors);
        message = Text(errors.Get());
        if (FAILED(hr) || !output)
        {
            if (message.empty())
                message = std::format("Compiler unavailable or failed ({:08X})", unsigned(hr));
            return {};
        }
        auto words = static_cast<const DWORD*>(output->GetBufferPointer());
        if (output->GetBufferSize() < 8 || output->GetBufferSize() % 4 || *words != version)
        {
            message = "Expected " + Profile(version);
            return {};
        }
        return { words, words + output->GetBufferSize() / sizeof(DWORD) };
    }
}
#endif
