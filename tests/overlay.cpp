// overlay/Overlay.hpp: the overlay's frame without a renderer, in a hidden window: which window it draws when it opens
// with and without a valid supporter token. (The renderers, OverlayD3D9.hpp and OverlayD3D11.hpp, need a device: the
// standalone header check compiles them.)

#define NOMINMAX
#include <windows.h>
#include "../overlay/Overlay.hpp"
#include "check.h"
#include <fstream>
#include <ctime>

namespace
{
    constexpr std::string_view TestKeys[] = { "ffca6bc45401a0dc4c67ce8e1c83e1c37292030173bada69beb9b9e6e57b9579bcddfa528698c4b41b2705993f4b03519a7bb38290b088a72903ba5bf0123c91" };
    constexpr char TestPrivate[] = "93ffea49e791f8e73934b494c0e0820782ea6b2499e3338c98360d54cb3452e1";

    // A token as the site makes it, signed now with the tests' key
    std::string Sign(int64_t issued, int64_t expires)
    {
        namespace s = asi_overlay::supporter;
        std::string body = std::string(s::Prefix) + ".00112233445566778899aabbccddeeff." + std::to_string(issued) + "." + std::to_string(expires);
        struct { BCRYPT_ECCKEY_BLOB header; unsigned char xyd[96]; } blob{ { BCRYPT_ECDSA_PRIVATE_P256_MAGIC, 32 }, {} };
        s::detail::Hex(TestKeys[0], blob.xyd, 64);
        s::detail::Hex(TestPrivate, blob.xyd + 64, 32);
        unsigned char digest[32], signature[64];
        std::string message(s::Context, sizeof(s::Context));
        message += body;
        s::detail::Sha256(s::detail::Cng::Get(), message, digest);
        BCRYPT_ALG_HANDLE algorithm = nullptr;
        BCRYPT_KEY_HANDLE key = nullptr;
        ULONG size = 0;
        BCryptOpenAlgorithmProvider(&algorithm, BCRYPT_ECDSA_P256_ALGORITHM, nullptr, 0);
        BCryptImportKeyPair(algorithm, nullptr, BCRYPT_ECCPRIVATE_BLOB, &key, reinterpret_cast<PUCHAR>(&blob), sizeof(blob), 0);
        BCryptSignHash(key, nullptr, digest, sizeof(digest), signature, sizeof(signature), &size, 0);
        BCryptDestroyKey(key);
        BCryptCloseAlgorithmProvider(algorithm, 0);
        static const char* table = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789-_";
        std::string text;
        uint32_t buffer = 0;
        int bits = 0;
        for (auto byte : signature)
        {
            buffer = (buffer << 8) | byte;
            bits += 8;
            while (bits >= 6) { bits -= 6; text += table[(buffer >> bits) & 63]; }
        }
        if (bits) text += table[(buffer << (6 - bits)) & 63];
        return body + "." + text;
    }

    void Write(const std::filesystem::path& file, const std::string& text)
    {
        std::ofstream out(file, std::ios::binary | std::ios::trunc);
        out << text;
    }

    struct Window
    {
        HWND hwnd = nullptr;
        Window()
        {
            WNDCLASSW wc{};
            wc.lpfnWndProc = DefWindowProcW;
            wc.hInstance = GetModuleHandleW(nullptr);
            wc.lpszClassName = L"FusionFixUtilsOverlayTest";
            RegisterClassW(&wc);
            hwnd = CreateWindowExW(0, wc.lpszClassName, L"overlay test", WS_OVERLAPPEDWINDOW, 0, 0, 1280, 720, nullptr, nullptr, wc.hInstance, nullptr);
        }
        ~Window() { if (hwnd) DestroyWindow(hwnd); }
    };

    // One frame; true when the window of this name was drawn in it
    bool Drew(asi_overlay::Overlay& overlay, const char* name)
    {
        asi_overlay::Overlay::Scope scope(overlay);
        // No renderer here: the font atlas is used as it is
        ImGui::GetIO().BackendFlags |= ImGuiBackendFlags_RendererHasTextures;
        overlay.NewFrame();
        auto window = ImGui::FindWindowByName(name);
        return window && window->Active;
    }
}

// For the renderers' tests: an overlay that opens like a supporter's
void OpenLikeSupporter(asi_overlay::Overlay& overlay, const std::filesystem::path& file)
{
    auto now = int64_t(std::time(nullptr));
    Write(file, Sign(now - 86400, now + 34 * 86400));
    overlay.supporterFile = file;
    overlay.supporterKeys = TestKeys;
    overlay.SetOpen(true);
}

TEST_CASE("overlay: without a valid supporter token the panel opens instead of the settings")
{
    Window window;
    REQUIRE(window.hwnd != nullptr);
    wchar_t temp[MAX_PATH] = {};
    GetTempPathW(MAX_PATH, temp);
    auto folder = std::filesystem::path(temp) / (L"ffu-overlay-" + std::to_wstring(GetCurrentProcessId()));
    std::filesystem::create_directories(folder);

    asi_overlay::Overlay overlay;
    REQUIRE(overlay.Initialize(window.hwnd, GetModuleHandleW(nullptr)));
    overlay.supporterFile = folder / L"supporter.token";
    CHECK(overlay.framed); // the default view

    // No token
    overlay.SetOpen(true);
    CHECK(overlay.IsOpen());
    CHECK(overlay.SupporterStatus() == asi_overlay::supporter::Status::Missing);
    CHECK(overlay.ShowsSupporterPanel());
    CHECK(Drew(overlay, "###FusionFixSupporter"));
    CHECK(!Drew(overlay, "###FusionFixOverlay"));
    overlay.SetOpen(false);
    CHECK(!overlay.ShowsSupporterPanel());

    // A text file saying so is no token
    Write(overlay.supporterFile, "supporter = 1\r\n");
    overlay.SetOpen(true);
    CHECK(overlay.SupporterStatus() == asi_overlay::supporter::Status::Malformed);
    CHECK(Drew(overlay, "###FusionFixSupporter"));
    overlay.SetOpen(false);

    // A token the overlay's own keys don't know (signed with the tests' key)
    auto now = int64_t(std::time(nullptr));
    Write(overlay.supporterFile, Sign(now - 86400, now + 34 * 86400));
    overlay.SetOpen(true);
    CHECK(overlay.SupporterStatus() == asi_overlay::supporter::Status::BadSignature);
    CHECK(Drew(overlay, "###FusionFixSupporter"));
    CHECK(!Drew(overlay, "###FusionFixOverlay"));
    overlay.SetOpen(false);

    int rows = 0, details = 0, wide = 0, other = 0;
    bool enabled = false;
    int amount = 5, mode = 0;
    float speed = 1, hours = 23.95f;
    auto camera = overlay.AddPage("Debug", "Camera", [&](asi_overlay::OverlayUI& ui)
    {
        ++rows;
        ui.Toggle("Free camera", enabled, "Move the camera independently.");
        ui.Percent("Speed", speed, 0.1f, 4.0f);
        ui.Slider("Time of day", hours, 0.0f, 23.0f + 59.0f / 60.0f, 1.0f / 60.0f, "23:57");
        ui.SliderInt("Distance", amount, 0, 10);
        ui.Combo("Mode", mode, { "Follow", "Orbit" });
        if (ui.Section("Position")) ui.Value("Height", "12 m");
        ui.Button("Restore camera");
        ui.Text("Camera controls");
    }, 0, [&](asi_overlay::OverlayUI&) { ++details; });
    auto time = overlay.AddPage("Debug", "Time", [&](asi_overlay::OverlayUI&) { ++other; });
    auto source = overlay.AddFullPage("Shaders", "Source", [&](asi_overlay::OverlayUI&) { ++wide; });

    // Valid: the settings window
    overlay.supporterKeys = TestKeys;
    overlay.SetOpen(true);
    CHECK(overlay.SupporterStatus() == asi_overlay::supporter::Status::Valid);
    CHECK(!overlay.ShowsSupporterPanel());
    CHECK(Drew(overlay, "###FusionFixOverlay"));
    CHECK(!Drew(overlay, "###FusionFixSupporter"));
    CHECK(rows == 2 && details == rows && wide == 0 && other == 0);
    {
        asi_overlay::Overlay::Scope scope(overlay);
        auto root = ImGui::FindWindowByName("###FusionFixOverlay");
        REQUIRE(root);
        CHECK(root->Pos.x == 0 && root->Pos.y == 0);
        CHECK(root->Size.x == ImGui::GetIO().DisplaySize.x && root->Size.y == ImGui::GetIO().DisplaySize.y);
        auto key = [&](ImGuiKey k)
        {
            ImGui::GetIO().AddKeyEvent(k, true);
            overlay.NewFrame();
            ImGui::GetIO().AddKeyEvent(k, false);
            overlay.NewFrame();
        };
        key(ImGuiKey_PageDown);
        CHECK(other == 2);
        key(ImGuiKey_E);
        CHECK(wide == 2 && rows == details);
        overlay.Gamepad(0x400);
        overlay.NewFrame();
        overlay.Gamepad(0);
        overlay.NewFrame();
        CHECK(rows > 2 && rows == details);
        key(ImGuiKey_RightArrow);
        CHECK(enabled);
        key(ImGuiKey_DownArrow);
        key(ImGuiKey_RightArrow);
        CHECK(std::abs(speed - 1.05f) < 0.001f);
        CHECK(hours == 23.95f);
        key(ImGuiKey_DownArrow);
        key(ImGuiKey_LeftArrow);
        CHECK(std::abs(hours - (23.0f + 56.0f / 60.0f)) < 0.001f);
        key(ImGuiKey_DownArrow);
        key(ImGuiKey_DownArrow);
        key(ImGuiKey_Enter);
        CHECK(ImGui::IsPopupOpen(nullptr, ImGuiPopupFlags_AnyPopup));
        key(ImGuiKey_Escape);
        CHECK(overlay.IsOpen() && !ImGui::IsPopupOpen(nullptr, ImGuiPopupFlags_AnyPopup));
    }
    {
        float x = 1, y = 2, z = 3;
        auto parse = [&](const char* text) { return asi_overlay::OverlayUI::ParseCoordinates(text, x, y, z); };
        CHECK(parse("1421.08, -195.24, .5") && x == 1421.08f && y == -195.24f && z == 0.5f);
        CHECK(parse("X 1.5   Y -2   Z 3") && x == 1.5f && y == -2 && z == 3);
        CHECK(parse("Vector3(4.0f, 5.0f, 6.0f)") && x == 4 && y == 5 && z == 6);
        CHECK(!parse("") && !parse("1, 2") && !parse("1, 2, 3, 4") && !parse("1, 2, 1e99") && !parse("nan nan nan"));
        CHECK(x == 4 && y == 5 && z == 6);
    }
    // Copy and paste on a focused row, with a clipboard of the test's own
    {
        static std::string clipboard;
        float x = 1, y = 2, z = 3;
        int changes = 0;
        auto page = overlay.AddPage("Debug", "Clipboard", [&](asi_overlay::OverlayUI& ui)
        {
            ui.Section("Teleport");
            if (ui.Coordinates("Place", x, y, z)) ++changes;
            ui.Value("Name", "Shown", nullptr, "Copied text");
        }, -200);
        overlay.SelectPage(page);
        asi_overlay::Overlay::Scope scope(overlay);
        auto& platform = ImGui::GetPlatformIO();
        auto get = platform.Platform_GetClipboardTextFn;
        auto set = platform.Platform_SetClipboardTextFn;
        platform.Platform_GetClipboardTextFn = [](ImGuiContext*) { return clipboard.c_str(); };
        platform.Platform_SetClipboardTextFn = [](ImGuiContext*, const char* text) { clipboard = text; };
        auto key = [&](ImGuiKey k, bool ctrl)
        {
            auto& io = ImGui::GetIO();
            if (ctrl) io.AddKeyEvent(ImGuiMod_Ctrl, true);
            io.AddKeyEvent(k, true);
            overlay.NewFrame();
            io.AddKeyEvent(k, false);
            if (ctrl) io.AddKeyEvent(ImGuiMod_Ctrl, false);
            overlay.NewFrame();
            overlay.NewFrame();
        };
        overlay.NewFrame();
        overlay.NewFrame();
        // The page opens on a section header; the compact view goes on to its first row
        key(ImGuiKey_C, true);
        CHECK(clipboard.empty());
        key(ImGuiKey_H, false);
        key(ImGuiKey_C, true);
        CHECK(clipboard == "1.00, 2.00, 3.00");
        key(ImGuiKey_Escape, false);
        key(ImGuiKey_UpArrow, false);
        clipboard.clear();
        for (int i = 0; i < 6 && clipboard.empty(); ++i)
        {
            key(ImGuiKey_C, true);
            if (clipboard.empty()) key(ImGuiKey_DownArrow, false);
        }
        CHECK(clipboard == "1.00, 2.00, 3.00");
        clipboard = "X 10 Y -20 Z 30.5";
        key(ImGuiKey_V, true);
        CHECK(changes == 1 && x == 10 && y == -20 && z == 30.5f);
        clipboard = "nothing";
        key(ImGuiKey_V, true);
        CHECK(changes == 1 && x == 10);
        key(ImGuiKey_DownArrow, false);
        key(ImGuiKey_C, true);
        CHECK(clipboard == "Copied text");
        // The compact view: a small window with the focused row, which still changes and moves on
        auto root = [] { return ImGui::FindWindowByName("###FusionFixOverlay"); };
        auto display = ImGui::GetIO().DisplaySize;
        key(ImGuiKey_H, false);
        CHECK(root()->Size.x < display.x / 1.5f && root()->Size.y < display.y / 4);
        clipboard.clear();
        key(ImGuiKey_C, true);
        CHECK(clipboard == "Copied text");
        key(ImGuiKey_UpArrow, false);
        key(ImGuiKey_C, true);
        CHECK(clipboard == "10.00, -20.00, 30.50");
        auto pageWindow = ImGui::GetCurrentContext()->NavWindow;
        auto row = ImGui::WindowRectRelToAbs(pageWindow, pageWindow->NavRectRel[0]);
        CHECK(std::abs(row.Min.y - pageWindow->Pos.y) < 1);
        key(ImGuiKey_DownArrow, false);
        row = ImGui::WindowRectRelToAbs(pageWindow, pageWindow->NavRectRel[0]);
        CHECK(std::abs(row.Min.y - pageWindow->Pos.y) < 1);
        key(ImGuiKey_Escape, false);
        CHECK(overlay.IsOpen() && root()->Size.x == display.x && root()->Size.y == display.y);
        platform.Platform_GetClipboardTextFn = get;
        platform.Platform_SetClipboardTextFn = set;
        overlay.Remove(page);
    }
    overlay.SetOpen(false);

    CHECK(overlay.Remove(camera) && overlay.Remove(time) && overlay.Remove(source));

    // Expired: the panel again, checked at each open
    Write(overlay.supporterFile, Sign(now - 35 * 86400, now - 60));
    overlay.SetOpen(true);
    CHECK(overlay.SupporterStatus() == asi_overlay::supporter::Status::Expired);
    CHECK(Drew(overlay, "###FusionFixSupporter"));
    overlay.SetOpen(false);

    // Removed (signed out): the panel
    std::filesystem::remove(overlay.supporterFile);
    overlay.SetOpen(true);
    CHECK(overlay.SupporterStatus() == asi_overlay::supporter::Status::Missing);
    overlay.SetOpen(false);

    // Escape closes the panel (the game doesn't see the key); the hotkey toggles it like the overlay
    overlay.SetOpen(true);
    LRESULT result = 0;
    CHECK(overlay.Message(window.hwnd, WM_KEYDOWN, VK_ESCAPE, 0, result));
    Drew(overlay, "###FusionFixSupporter");
    CHECK(!overlay.IsOpen());
    overlay.hotkeyCtrl = false;
    CHECK(overlay.Message(window.hwnd, WM_KEYDOWN, VK_F10, 0, result));
    CHECK(overlay.ShowsSupporterPanel());
    CHECK(overlay.Message(window.hwnd, WM_KEYDOWN, VK_F10, 0, result));
    CHECK(!overlay.IsOpen());

    overlay.Shutdown();
    std::error_code ec;
    std::filesystem::remove_all(folder, ec);
}
