#define NOMINMAX
#include <d3d9.h>
#include "../overlay/shaders/Page.hpp"
#include "../overlay/shaders/Device10.hpp"
#include "../overlay/shaders/Device11.hpp"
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

TEST_CASE("shaders: D3D11 reflection, live rendering, getter identity and command lists")
{
    using Microsoft::WRL::ComPtr;
    std::string message;
    auto ps = CompileDXBC({ "cbuffer Tint : register(b3) { float4 color; }; float4 main() : SV_Target { return color; }", true },
        "ps_5_0", message);
    REQUIRE(!ps.empty());
    CHECK(DXBCProfile(ps) == "ps_5_0");
    CHECK(Disassemble(ps).find("ps_5_0") != std::string::npos);
    auto layout = BufferLayout(ps);
    CHECK(layout.find("b3  Tint") != std::string::npos);
    CHECK(layout.find("+0  color  (16 bytes)") != std::string::npos);
    ComPtr<ID3D11Device> device;
    ComPtr<ID3D11DeviceContext> context;
    REQUIRE(SUCCEEDED(D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, 0, nullptr, 0,
        D3D11_SDK_VERSION, &device, nullptr, &context)));
    auto state = Capture11::Attach(device.Get());
    REQUIRE(state->complete);
    state->watching = true;
    state->folder = fs::temp_directory_path() / std::format("dxbc-{}-{}", GetCurrentProcessId(), GetTickCount64());
    state->overrides = false;
    ComPtr<ID3D11PixelShader> original, current;
    REQUIRE(SUCCEEDED(device->CreatePixelShader(ps.data(), ps.size() * 4, nullptr, &original)));
    REQUIRE(state->entries.size() == 1);
    {
        OverlayPass pass;
        auto overlay = CompileDXBC({ "float4 main() : SV_Target { return 0; }", true }, "ps_5_0", message);
        ComPtr<ID3D11PixelShader> ignored;
        REQUIRE(SUCCEEDED(device->CreatePixelShader(overlay.data(), overlay.size() * 4, nullptr, &ignored)));
        CHECK(state->entries.size() == 1);
    }
    auto& shader = state->entries.front();
    CHECK(shader.code == ps);
    CHECK(shader.hash == Hash(std::as_bytes(std::span(ps))));
    context->PSSetShader(original.Get(), nullptr, 0);
    Source red{ "float4 main() : SV_Target { return float4(1,0,0,1); }", true };
    REQUIRE(state->Apply(shader, red));
    auto replacement = shader.replacement;
    CHECK(!state->Apply(shader, { "invalid", true }));
    CHECK(!state->Apply(shader, { "float4 main(float4 c : TEXCOORD7) : SV_Target { return c; }", true }));
    CHECK(shader.replacement == replacement);
    context->PSGetShader(&current, nullptr, nullptr);
    CHECK(current == original);
    Capture11::PS::ReadBack::Previous(context.Get())(context.Get(), &current, nullptr, nullptr);
    CHECK(uintptr_t(current.Get()) == replacement);
    auto vs = CompileDXBC({ "float4 main(uint id : SV_VertexID) : SV_Position { return float4(id == 2 ? 3 : -1, id == 1 ? 3 : -1, 0, 1); }", true },
        "vs_5_0", message);
    ComPtr<ID3D11VertexShader> vertex;
    REQUIRE(SUCCEEDED(device->CreateVertexShader(vs.data(), vs.size() * 4, nullptr, &vertex)));
    REQUIRE(state->entries.size() == 2);
    context->VSSetShader(vertex.Get(), nullptr, 0);
    context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    CD3D11_VIEWPORT viewport(0.f, 0.f, 1.f, 1.f);
    context->RSSetViewports(1, &viewport);
    CD3D11_TEXTURE2D_DESC desc(DXGI_FORMAT_R8G8B8A8_UNORM, 1, 1, 1, 1, D3D11_BIND_RENDER_TARGET);
    ComPtr<ID3D11Texture2D> target, staging;
    ComPtr<ID3D11RenderTargetView> view;
    REQUIRE(SUCCEEDED(device->CreateTexture2D(&desc, nullptr, &target)));
    REQUIRE(SUCCEEDED(device->CreateRenderTargetView(target.Get(), nullptr, &view)));
    desc.BindFlags = 0;
    desc.Usage = D3D11_USAGE_STAGING;
    desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    REQUIRE(SUCCEEDED(device->CreateTexture2D(&desc, nullptr, &staging)));
    context->OMSetRenderTargets(1, view.GetAddressOf(), nullptr);
    auto draw = [&]() -> DWORD
    {
        float clear[4]{};
        context->ClearRenderTargetView(view.Get(), clear);
        context->Draw(3, 0);
        context->CopyResource(staging.Get(), target.Get());
        D3D11_MAPPED_SUBRESOURCE mapped{};
        if (FAILED(context->Map(staging.Get(), 0, D3D11_MAP_READ, 0, &mapped)))
            return 1;
        auto pixel = *static_cast<DWORD*>(mapped.pData);
        context->Unmap(staging.Get(), 0);
        return pixel;
    };
    CHECK(draw() == 0xff0000ff);
    shader.hidden = true;
    CHECK(draw() == 0);
    shader.hidden = false;
    state->Frame();
    CHECK(shader.last == 2);
    ComPtr<ID3D11DeviceContext> deferred;
    REQUIRE(SUCCEEDED(device->CreateDeferredContext(0, &deferred)));
    deferred->PSSetShader(original.Get(), nullptr, 0);
    deferred->PSGetShader(&current, nullptr, nullptr);
    CHECK(current == original);
    deferred->Draw(3, 0);
    ComPtr<ID3D11CommandList> list;
    REQUIRE(SUCCEEDED(deferred->FinishCommandList(FALSE, &list)));
    CHECK(shader.draws == 0);
    context->ExecuteCommandList(list.Get(), TRUE);
    context->ExecuteCommandList(list.Get(), TRUE);
    CHECK(shader.draws == 2);
    ComPtr<ID3D11Device1> extended;
    if (SUCCEEDED(device.As(&extended)))
    {
        ComPtr<ID3D11DeviceContext1> recording;
        REQUIRE(SUCCEEDED(extended->CreateDeferredContext1(0, &recording)));
        REQUIRE(Capture11::Read(recording.Get()));
        recording->PSSetShader(original.Get(), nullptr, 0);
        Capture11::PS::ReadBack::Previous(recording.Get())(recording.Get(), &current, nullptr, nullptr);
        CHECK(uintptr_t(current.Get()) == replacement);
    }
    state->Drop(shader);
    Capture11::PS::ReadBack::Previous(context.Get())(context.Get(), &current, nullptr, nullptr);
    CHECK(current == original);
    REQUIRE(red.Save(state->folder, shader.hash));
    Capture11::Detach(device.Get());
    auto fresh = Capture11::Attach(device.Get());
    fresh->folder = state->folder;
    fresh->overrides = true;
    REQUIRE(SUCCEEDED(device->CreatePixelShader(ps.data(), ps.size() * 4, nullptr, &original)));
    REQUIRE(fresh->entries.size() == 1);
    CHECK(fresh->entries.front().applied.text == red.text);
    context->PSSetShader(original.Get(), nullptr, 0);
    CHECK(draw() == 0xff0000ff);
    Capture11::Detach(device.Get());
    fs::remove_all(state->folder);
}

TEST_CASE("shaders: D3D10 stage replacement, counting and revert")
{
    using Microsoft::WRL::ComPtr;
    auto module = LoadLibraryExW(L"d3d10.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
    REQUIRE(module);
    auto create = reinterpret_cast<decltype(&D3D10CreateDevice)>(GetProcAddress(module, "D3D10CreateDevice"));
    REQUIRE(create);
    ComPtr<ID3D10Device> device;
    REQUIRE(SUCCEEDED(create(nullptr, D3D10_DRIVER_TYPE_WARP, nullptr, 0, D3D10_SDK_VERSION, &device)));
    auto state = Capture10::Attach(device.Get());
    REQUIRE(state->complete);
    state->watching = true;
    state->overrides = false;
    std::string message;
    auto code = CompileDXBC({ "float4 main() : SV_Target { return 1; }", true }, "ps_4_0", message);
    REQUIRE(!code.empty());
    ComPtr<ID3D10PixelShader> original, current;
    REQUIRE(SUCCEEDED(device->CreatePixelShader(code.data(), code.size() * 4, &original)));
    REQUIRE(state->entries.size() == 1);
    auto& shader = state->entries.front();
    CHECK(shader.profile == "ps_4_0");
    device->PSSetShader(original.Get());
    REQUIRE(state->Apply(shader, { "float4 main() : SV_Target { return 0; }", true }));
    device->PSGetShader(&current);
    CHECK(current == original);
    Capture10::ReadPS::Previous(device.Get())(device.Get(), &current);
    CHECK(uintptr_t(current.Get()) == shader.replacement);
    shader.hidden = true;
    device->Draw(3, 0);
    CHECK(shader.draws == 1);
    state->Drop(shader);
    Capture10::ReadPS::Previous(device.Get())(device.Get(), &current);
    CHECK(current == original);
    device->ClearState();
    CHECK(!state->bound[0]);
    Capture10::Detach(device.Get());
}
