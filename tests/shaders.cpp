#define NOMINMAX
#include <d3d9.h>
#include "../overlay/shaders/Page.hpp"
#include "check.h"

using namespace asi_overlay::shaders;

TEST_CASE("shaders: CRC32 and override round trip")
{
    CHECK(Hash(std::as_bytes(std::span("123456789", 9))) == "CBF43926");
    auto folder = fs::temp_directory_path() / std::format("shader-test-{}-{}", GetCurrentProcessId(), GetTickCount64());
    Source saved{ "ps_1_1\nmov r0, v0\n" }, loaded;
    CHECK(!loaded.Load(folder, "12345678"));
    REQUIRE(saved.Save(folder, "12345678"));
    REQUIRE(loaded.Load(folder, "12345678"));
    CHECK(loaded.text == saved.text && !loaded.hlsl);
    saved = { "float4 main() : COLOR { return 1; }", true };
    REQUIRE(saved.Save(folder, "12345678"));
    REQUIRE(loaded.Load(folder, "12345678"));
    CHECK(loaded.text == saved.text && loaded.hlsl);
    fs::remove_all(folder);
}

TEST_CASE("shaders: legacy assembly, disassembly and reassembly")
{
    std::string message;
    for (auto [version, text] : std::initializer_list<std::pair<DWORD, const char*>>{
        { 0xfffe0101, "vs_1_1\nmov oPos, v0\n" },
        { 0xffff0101, "ps_1_1\ndef c0, 1, 0, 0, 1\nmov r0, c0\n" },
        { 0xffff0104, "ps_1_4\nmov r0, v0\n" },
        { 0xffff0200, "ps_2_0\nmov oC0, c0\n" },
        { 0xffff0300, "ps_3_0\nmov oC0, c0\n" } })
    {
        auto code = Compile({ text }, version, message);
        if (code.empty())
            std::printf("%s %s\n", text, message.c_str());
        REQUIRE(!code.empty());
        CHECK(code.front() == version && code.back() == 0xffff);
        auto assembly = Disassemble(code);
        auto roundTrip = Compile({ assembly }, version, message);
        if (roundTrip.empty())
            std::printf("%s %s\n", assembly.c_str(), message.c_str());
        CHECK(roundTrip == code);
    }
    CHECK(!Compile({ "float4 main() : COLOR { return 1; }", true }, 0xffff0300, message).empty());
    CHECK(Compile({ "ps_2_0\nmov oC0, c0\n" }, 0xffff0300, message).empty());
    CHECK(!message.empty());
}

TEST_CASE("shaders: SDK device creation, binding, replacement and rollback")
{
    using State = Capture<IDirect3DDevice9, IDirect3DVertexShader9*, IDirect3DPixelShader9*>;
    using Microsoft::WRL::ComPtr;
    auto module = LoadLibraryExW(L"d3d9.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
    if (!module)
        return;
    auto create = reinterpret_cast<decltype(&Direct3DCreate9)>(GetProcAddress(module, "Direct3DCreate9"));
    ComPtr<IDirect3D9> factory;
    if (create)
        factory.Attach(create(D3D_SDK_VERSION));
    if (!factory)
        return;
    HWND window = CreateWindowW(L"STATIC", L"", WS_POPUP, 0, 0, 64, 64, nullptr, nullptr, nullptr, nullptr);
    D3DPRESENT_PARAMETERS params{};
    params.Windowed = TRUE;
    params.SwapEffect = D3DSWAPEFFECT_DISCARD;
    params.hDeviceWindow = window;
    ComPtr<IDirect3DDevice9> device;
    // Headless builders may have no D3D9 adapter. Compiler and persistence tests run everywhere.
    if (window && SUCCEEDED(factory->CreateDevice(0, D3DDEVTYPE_HAL, window, D3DCREATE_SOFTWARE_VERTEXPROCESSING, &params, &device)))
    {
        auto state = State::Attach(device.Get());
        REQUIRE(state->complete);
        CHECK(State::Attach(device.Get()) == state);
        std::string message;
        auto code = Compile({ "ps_2_0\nmov oC0, c0\n" }, 0xffff0200, message);
        REQUIRE(!code.empty());
        ComPtr<IDirect3DPixelShader9> original, current;
        REQUIRE(SUCCEEDED(device->CreatePixelShader(code.data(), &original)));
        REQUIRE(state->entries.size() == 1);
        auto& shader = state->entries.front();
        CHECK(shader.code == code);
        CHECK(shader.pixel);
        state->selected = &shader;
        Editor editor;
        editor.Sync(*state->selected);
        REQUIRE(!editor.buffer.empty());
        CHECK(std::string_view(editor.buffer.data()).find("ps_2_0") != std::string_view::npos);
        editor.buffer[0] = 'X';
        editor.Sync(*state->selected);
        CHECK(editor.buffer[0] == 'X');
        REQUIRE(shader.constants.size() == 1);
        CHECK(shader.constants[0].first == 0);
        REQUIRE(state->Apply(shader, { "ps_2_0\ndef c0, 1, 0, 0, 1\nmov oC0, c0\n" }));
        auto replacement = shader.replacement;
        CHECK(replacement != 0 && replacement != shader.original);
        CHECK(!state->Apply(shader, { "invalid" }));
        CHECK(shader.replacement == replacement);
        CHECK(SUCCEEDED(device->SetPixelShader(original.Get())));
        REQUIRE(SUCCEEDED(State::ReadPS::Previous(device.Get())(device.Get(), &current)));
        CHECK(uintptr_t(current.Get()) == replacement);
        REQUIRE(SUCCEEDED(device->GetPixelShader(&current)));
        CHECK(current.Get() == original.Get());
        state->watching = true;
        shader.hidden = true;
        CHECK(state->Skip());
        state->Frame();
        CHECK(shader.last == 1 && shader.draws == 0);
        state->Drop(shader);
        REQUIRE(SUCCEEDED(State::ReadPS::Previous(device.Get())(device.Get(), &current)));
        CHECK(current.Get() == original.Get());
        CHECK(state->entries.size() == 1);
        REQUIRE(state->Apply(shader, { "ps_2_0\nmov oC0, c1\n" }));
        State::Detach(device.Get());
        CHECK(!shader.replacement);
        CHECK(!State::Lookup(device.Get()));
        state = State::Attach(device.Get());
        device->SetPixelShader(nullptr);
        current.Reset();
        original.Reset();
        auto key = device.Get();
        device.Reset();
        CHECK(!State::Lookup(key));
    }
    else
        std::printf("No D3D9 HAL device available, skipping live binding checks.\n");
    if (window)
        DestroyWindow(window);
}

TEST_CASE("shaders: inherited selection draws in a fresh editor")
{
    using State = Capture<IDirect3DDevice9, IDirect3DVertexShader9*, IDirect3DPixelShader9*>;
    State state;
    state.overrides = false;
    std::string message;
    auto code = Compile({ "ps_2_0\nmov oC0, c0\n" }, 0xffff0200, message);
    REQUIRE(!code.empty());
    state.Add(true, 1, code, {}, 0);
    state.selected = &state.entries.front();

    auto previous = ImGui::GetCurrentContext();
    auto context = ImGui::CreateContext();
    ImGui::SetCurrentContext(context);
    auto& io = ImGui::GetIO();
    io.DisplaySize = { 960, 600 };
    io.IniFilename = nullptr;
    io.BackendFlags |= ImGuiBackendFlags_RendererHasTextures;
    ImGui::NewFrame();
    ImGui::SetNextWindowSize({ 900, 560 });
    ImGui::Begin("Shaders");
    Editor editor;
    editor.Draw(state);
    ImGui::End();
    ImGui::Render();
    CHECK(editor.loaded == state.selected);
    CHECK(!editor.buffer.empty());
    CHECK(ImGui::GetDrawData()->TotalVtxCount > 0);
    ImGui::DestroyContext(context);
    ImGui::SetCurrentContext(previous);
}
