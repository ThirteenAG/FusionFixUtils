#pragma once
// Only builds that define ASI_OVERLAY (debug builds) have the overlay; the others get empty stubs
#ifndef ASI_OVERLAY
#include "Disabled.hpp"
#else
#include "SettingsModel.hpp"
#include "Extensions.hpp"
#include "fonts/FallbackFont.hpp"
#include "MessageGate.hpp"
#include "Supporter.hpp"
#include <float.h>
#include <shellapi.h>
#pragma comment(lib, "shell32.lib")
#include "imgui.h"
#include "imgui_internal.h"
#include "backends/imgui_impl_win32.h"
#include <mutex>
#include <cstdio>
#include <atomic>
#include <cstdarg>
#include <charconv>
#include <cmath>

extern IMGUI_IMPL_API LRESULT ImGui_ImplWin32_WndProcHandler(HWND, UINT, WPARAM, LPARAM);

namespace asi_overlay
{
    // What extension pages draw with: rows in the overlay's idiom (label left, control right, hint in the details pane).
    // Plain ImGui calls work too: the overlay's context is current while a page draws. Nothing is saved by the overlay:
    // extensions own their state (keep it in statics or your own objects).
    class OverlayUI
    {
    public:
        OverlayUI(float labelWidth, float controlWidth, std::string& status, std::string& hoverStatus)
            : labelWidth(labelWidth), controlWidth(controlWidth), status(status), hoverStatus(hoverStatus) {}

        static int Direction()
        {
            if ((ImGui::GetCurrentContext()->LastItemData.ItemFlags & ImGuiItemFlags_Disabled) || !ImGui::IsItemFocused() || ImGui::IsItemActive() || ImGui::IsPopupOpen(nullptr, ImGuiPopupFlags_AnyPopup)) return 0;
            auto pressed = [](ImGuiKey a, ImGuiKey b, ImGuiKey c)
            {
                return ImGui::IsKeyPressed(a) || ImGui::IsKeyPressed(b) || ImGui::IsKeyPressed(c);
            };
            int step = int(pressed(ImGuiKey_RightArrow, ImGuiKey_GamepadDpadRight, ImGuiKey_GamepadLStickRight))
                     - int(pressed(ImGuiKey_LeftArrow, ImGuiKey_GamepadDpadLeft, ImGuiKey_GamepadLStickLeft));
            if (step) ImGui::NavMoveRequestCancel();
            return step;
        }

        // Keep one navigation target per row, including both arrow hit areas.
        void Label(const char* label)
        {
            ImGui::PushID(label);
            ImGui::PushStyleColor(ImGuiCol_NavCursor, ImVec4(0, 0, 0, 0));
            start = ImGui::GetCursorScreenPos();
            float f = ImGui::GetFontSize();
            ImGui::Dummy(ImVec2(labelWidth, ImGui::GetFrameHeight()));
            ImGui::SameLine(0, 0);
            ImGui::SetNextItemWidth(controlWidth);
            auto draw = ImGui::GetWindowDrawList();
            draw->PushClipRect(start, ImVec2(start.x + labelWidth - f * 0.4f, start.y + ImGui::GetFrameHeight()), true);
            draw->AddText(ImVec2(start.x + f, start.y + ImGui::GetStyle().FramePadding.y), ImGui::GetColorU32(ImGuiCol_Text), label);
            draw->PopClipRect();
        }

        bool End(const char* hint, bool result) { return End(hint, result, [] {}); }
        // extra runs last, with the row's control as the last item and its id on the stack
        template<typename Extra>
        bool End(const char* hint, bool result, Extra extra)
        {
            auto draw = ImGui::GetWindowDrawList();
            ImVec2 end(start.x + labelWidth + controlWidth, start.y + ImGui::GetFrameHeight());
            auto& g = *ImGui::GetCurrentContext();
            bool hover = ImGui::IsWindowHovered() && ImGui::IsMouseHoveringRect(start, end) && !g.NavHighlightItemUnderNav;
            if (hover && !ImGui::IsAnyItemActive() && ImGui::GetItemID() && !(g.LastItemData.ItemFlags & ImGuiItemFlags_Disabled)
                && (g.IO.MouseDelta.x || g.IO.MouseDelta.y || ImGui::IsMouseClicked(0)))
                ImGui::SetFocusID(ImGui::GetItemID(), ImGui::GetCurrentWindow());
            auto faint = ImGui::GetColorU32(ImGuiCol_Text, 0.10f);
            draw->AddLine(ImVec2(start.x, end.y), end, faint);
            if (hover && hint) hoverStatus = hint;
            else Hint(hint);
            if (ImGui::IsItemFocused() || hover)
            {
                auto clear = ImGui::GetColorU32(ImGuiCol_Text, 0.015f);
                auto edge = ImGui::GetColorU32(ImGuiCol_Text, 0.22f);
                draw->AddRectFilledMultiColor(start, end, edge, faint, edge, clear);
                draw->AddRect(start, end, ImGui::GetColorU32(ImGuiCol_Text, 0.67f));
            }
            ImGui::PopStyleColor();
            extra();
            ImGui::PopID();
            return result;
        }

        static bool HeldLong()
        {
            for (auto key : { ImGuiKey_LeftArrow, ImGuiKey_RightArrow, ImGuiKey_GamepadDpadLeft, ImGuiKey_GamepadDpadRight, ImGuiKey_GamepadLStickLeft, ImGuiKey_GamepadLStickRight })
                if (ImGui::GetKeyData(key)->DownDuration > 1.0f) return true;
            return false;
        }

        // Ctrl and a key on the focused row, not while it is being edited
        static bool Shortcut(ImGuiKey key)
        {
            return ImGui::IsItemFocused() && !ImGui::IsItemActive() && ImGui::GetIO().KeyCtrl && ImGui::IsKeyPressed(key, false);
        }

        int Selector(const char* preview, int index, int count, bool& activate)
        {
            float f = ImGui::GetFontSize();
            auto pos = ImGui::GetCursorScreenPos();
            activate = ImGui::InvisibleButton("##v", ImVec2(controlWidth, ImGui::GetFrameHeight()), ImGuiButtonFlags_EnableNav);
            if (ImGui::IsItemFocused() && !ImGui::IsPopupOpen(nullptr, ImGuiPopupFlags_AnyPopup)
                && !(ImGui::GetCurrentContext()->LastItemData.ItemFlags & ImGuiItemFlags_Disabled)
                && (ImGui::IsKeyPressed(ImGuiKey_Enter, false) || ImGui::IsKeyPressed(ImGuiKey_GamepadFaceDown, false)))
                activate = true;
            int step = Direction();
            float x = ImGui::GetIO().MousePos.x - pos.x;
            if (activate && ImGui::IsMouseReleased(ImGuiMouseButton_Left) && ImGui::IsItemHovered() && (x < f * 2 || x > controlWidth - f * 2))
            {
                step = x < f * 2 ? -1 : 1;
                activate = false;
            }
            auto draw = ImGui::GetWindowDrawList();
            float y = pos.y + ImGui::GetFrameHeight() * 0.5f;
            for (int sign : { -1, 1 })
            {
                float edge = pos.x + controlWidth * 0.5f + sign * (controlWidth * 0.5f - f);
                for (int side : { -1, 1 })
                    draw->AddLine(ImVec2(edge, y), ImVec2(edge - sign * f * 0.22f, y + side * f * 0.27f), ImGui::GetColorU32(ImGuiCol_Text), f * 0.075f);
            }
            ImGui::RenderTextClipped(ImVec2(pos.x + f * 1.6f, pos.y), ImVec2(pos.x + controlWidth - f * 1.6f, y * 2 - pos.y), preview, nullptr, nullptr, ImVec2(0.5f, 0.5f));
            int segments = std::min(count, 48);
            float w = std::min(controlWidth * 0.68f, f * 1.6f * segments);
            float bottom = pos.y + ImGui::GetFrameHeight() - f * 0.24f;
            for (int i = 0; i < segments; ++i)
            {
                float left = pos.x + (controlWidth - w) / 2 + w * i / segments;
                draw->AddLine(ImVec2(left, bottom), ImVec2(left + w / segments * 0.9f, bottom),
                    ImGui::GetColorU32(ImGuiCol_Text, index >= 0 && i == index * segments / count ? 1.0f : 0.26f), f * 0.11f);
            }
            return step;
        }

        bool Toggle(const char* label, bool& value, const char* hint = nullptr)
        {
            Label(label);
            bool activate;
            int step = Selector(value ? "On" : "Off", int(value), 2, activate);
            if (activate || step) value = !value;
            return End(hint, activate || step);
        }

        template<typename T>
        bool Track(ImGuiDataType type, T& value, T low, T high, const char* format, ImGuiSliderFlags flags = 0)
        {
            auto pos = ImGui::GetCursorScreenPos();
            for (auto color : { ImGuiCol_FrameBg, ImGuiCol_FrameBgHovered, ImGuiCol_FrameBgActive, ImGuiCol_SliderGrab, ImGuiCol_SliderGrabActive })
                ImGui::PushStyleColor(color, ImVec4(0, 0, 0, 0));
            bool changed = ImGui::SliderScalar("##v", type, &value, &low, &high, format, flags);
            ImGui::PopStyleColor(5);
            float t = high == low ? 0 : float(std::clamp((double(value) - low) / (double(high) - low), 0.0, 1.0));
            float f = ImGui::GetFontSize();
            auto draw = ImGui::GetWindowDrawList();
            float y = pos.y + ImGui::GetFrameHeight() - f * 0.24f;
            for (int i = 0; i <= 40; ++i)
            {
                float x = pos.x + f + (controlWidth - 2 * f) * i / 40;
                draw->AddLine(ImVec2(x, y), ImVec2(x, y - f * (i % 5 ? 0.12f : 0.23f)),
                    ImGui::GetColorU32(ImGuiCol_Text, i <= t * 40 ? 0.85f : 0.32f), f * 0.09f);
            }
            float x = pos.x + f + (controlWidth - 2 * f) * t;
            draw->AddRectFilled(ImVec2(x - f * 0.13f, y - f * 0.35f), ImVec2(x + f * 0.13f, y + 1), ImGui::GetColorU32(ImGuiCol_Text));
            return changed;
        }

        bool Slider(const char* label, float& value, float min, float max, const char* format = "%.2f", const char* hint = nullptr)
        {
            Label(label);
            bool changed = Track(ImGuiDataType_Float, value, min, max, format);
            int step = Direction();
            if (step) value = std::clamp(value + step * (max - min) / 100, min, max);
            return End(hint, changed || step);
        }
        // Shows a text of its own for the value: a time, a name, a number in another unit. The value moves in whole steps.
        bool Slider(const char* label, float& value, float min, float max, float step, const std::string& shown, const char* hint = nullptr)
        {
            std::string literal;
            for (char c : shown) { literal += c; if (c == '%') literal += '%'; }
            Label(label);
            float moved = value;
            bool changed = Track(ImGuiDataType_Float, moved, min, max, literal.c_str(), ImGuiSliderFlags_NoInput);
            int direction = Direction();
            // Sliders with very many steps go ten at a time once the key has been held for a second
            if (direction && (max - min) / step > 500 && HeldLong()) direction *= 10;
            if (direction) moved = value + direction * step;
            if (changed || direction)
            {
                moved = std::clamp(std::round(moved / step) * step, min, max);
                changed = moved != value;
                value = moved;
            }
            return End(hint, changed);
        }
        // A factor: 1 is 100 %
        bool Percent(const char* label, float& value, float min, float max, const char* hint = nullptr)
        {
            return Slider(label, value, min, max, max - min > 1.0f ? 0.05f : 0.01f, std::to_string(std::lround(value * 100.0f)) + "%", hint);
        }
        bool SliderInt(const char* label, int& value, int min, int max, const char* format = "%d", const char* hint = nullptr)
        {
            Label(label);
            bool changed = Track(ImGuiDataType_S32, value, min, max, format);
            int step = Direction();
            if (step) value = int(std::clamp(double(value) + step, double(min), double(max)));
            return End(hint, changed || step);
        }

        bool Combo(const char* label, int& index, const std::vector<std::string>& items, const char* hint = nullptr, const char* fallback = "")
        {
            Label(label);
            bool activate;
            int count = int(items.size());
            int step = Selector(index >= 0 && index < count ? items[index].c_str() : fallback, index, count, activate);
            bool changed = false;
            if (step && count)
            {
                index = index < 0 ? (step > 0 ? 0 : count - 1) : (index + step + count) % count;
                changed = true;
            }
            if (activate)
            {
                ImGui::OpenPopup("choices");
                ImGui::SetNextWindowPos(ImVec2(ImGui::GetItemRectMin().x, ImGui::GetItemRectMax().y), ImGuiCond_Appearing);
            }
            if (ImGui::IsPopupOpen("choices"))
                ImGui::SetNextWindowSizeConstraints(ImVec2(controlWidth, 0), ImVec2(std::max(controlWidth, ImGui::GetIO().DisplaySize.x * 0.6f), ImGui::GetIO().DisplaySize.y * 0.55f));
            ImGui::PushStyleColor(ImGuiCol_NavCursor, ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));
            if (ImGui::BeginPopup("choices"))
            {
                if (!count) ImGui::TextDisabled("No value can be used now");
                for (int i = 0; i < count; ++i)
                {
                    ImGui::PushID(i);
                    if (ImGui::Selectable(items[i].c_str(), i == index))
                    {
                        index = i;
                        changed = true;
                    }
                    if (i == index) ImGui::SetItemDefaultFocus();
                    ImGui::PopID();
                }
                ImGui::EndPopup();
            }
            ImGui::PopStyleColor();
            return End(hint, changed);
        }

        // action: the button's own text, "Open >" (a dialog or page follows) when there is none
        bool Button(const char* label, const char* hint = nullptr, const char* action = nullptr)
        {
            Label(label);
            return End(hint, ImGui::Button(action ? (std::string(action) + "##" + label).c_str() : "Open   >", ImVec2(controlWidth, 0)));
        }
        // A read-only text. Click, Enter or Ctrl+C copies it (copy: what goes to the clipboard, the text itself without it).
        void Value(const char* label, const std::string& value, const char* hint = nullptr, const std::string& copy = {})
        {
            Label(label);
            auto pos = ImGui::GetCursorScreenPos();
            bool clicked = ImGui::InvisibleButton("##v", ImVec2(controlWidth, ImGui::GetFrameHeight()), ImGuiButtonFlags_EnableNav);
            auto id = ImGui::GetItemID();
            if (clicked || Shortcut(ImGuiKey_C))
            {
                ImGui::SetClipboardText((copy.empty() ? value : copy).c_str());
                copied = id;
                copiedAt = ImGui::GetTime();
            }
            bool showCopied = copied == id && ImGui::GetTime() >= copiedAt && ImGui::GetTime() - copiedAt < 1.0;
            ImGui::RenderTextClipped(pos, ImGui::GetItemRectMax(), showCopied ? "Copied" : value.c_str(), nullptr, nullptr, ImVec2(0.5f, 0.5f));
            End((std::string(hint ? hint : "") + (hint ? "\n" : "") + "Click, Enter or Ctrl+C copies it.").c_str(), false);
        }
        // Three coordinates in one field to type into. Ctrl+C and Ctrl+V on the row, or its right-click menu, copy and paste
        // them; any text with exactly three numbers is accepted. True when they were changed.
        bool Coordinates(const char* label, float& x, float& y, float& z, const char* hint = nullptr)
        {
            Label(label);
            char stored[128];
            snprintf(stored, sizeof(stored), "%.2f, %.2f, %.2f", x, y, z);
            auto id = ImGui::GetID("##coordinates");
            char* typed = editing == id ? editText : stored; // the game may move the values while they are being typed
            bool enter = ImGui::InputText("##coordinates", typed, sizeof(stored), ImGuiInputTextFlags_EnterReturnsTrue | ImGuiInputTextFlags_AutoSelectAll);
            bool changed = false, ended = ImGui::IsItemDeactivatedAfterEdit();
            if (enter || ended) changed = ParseCoordinates(typed, x, y, z);
            if (ImGui::IsItemActive())
            {
                if (typed != editText) std::memcpy(editText, stored, sizeof(stored));
                editing = id;
            }
            else if (editing == id) editing = 0;
            snprintf(stored, sizeof(stored), "%.2f, %.2f, %.2f", x, y, z);
            auto paste = [&] { auto text = ImGui::GetClipboardText(); return text && ParseCoordinates(text, x, y, z); };
            if (Shortcut(ImGuiKey_C)) ImGui::SetClipboardText(stored);
            if (Shortcut(ImGuiKey_V)) changed |= paste();
            if (ImGui::IsItemFocused() && !ImGui::IsItemActive() && ImGui::IsKeyPressed(ImGuiKey_GamepadFaceUp, false)) ImGui::OpenPopup("copy");
            bool result = End((std::string(hint ? hint : "") + (hint ? "\n" : "") + "Ctrl+C copies, Ctrl+V pastes three numbers.").c_str(), changed, [&]
            {
                if (ImGui::BeginPopupContextItem("copy"))
                {
                    if (ImGui::MenuItem("Copy", "Ctrl+C")) ImGui::SetClipboardText(stored);
                    if (ImGui::MenuItem("Paste", "Ctrl+V")) changed |= paste();
                    ImGui::EndPopup();
                }
            });
            return result || changed;
        }
        // "1, 2, 3", "X 1.5  Y -2  Z 3", "Vector3(1.0f, 2.0f, 3.0f)"
        static bool ParseCoordinates(std::string_view text, float& x, float& y, float& z)
        {
            float found[3];
            int count = 0;
            auto digit = [](char c) { return c >= '0' && c <= '9'; };
            auto name = [&](char c) { return digit(c) || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '_'; };
            for (size_t i = 0; i < text.size();)
            {
                if (name(text[i]) && !digit(text[i]))
                {
                    while (i < text.size() && name(text[i])) ++i;
                    continue;
                }
                size_t number = i + (text[i] == '-');
                if (number < text.size() && text[number] == '.') ++number;
                if (number >= text.size() || !digit(text[number])) { ++i; continue; }
                float value;
                auto [end, error] = std::from_chars(text.data() + i, text.data() + text.size(), value);
                if (error != std::errc() || !std::isfinite(value) || count == 3) return false;
                found[count++] = value;
                i = size_t(end - text.data());
            }
            if (count != 3) return false;
            x = found[0]; y = found[1]; z = found[2];
            return true;
        }
        void Text(const char* format, ...) IM_FMTARGS(2)
        {
            va_list args;
            va_start(args, format);
            ImGui::TextWrappedV(format, args);
            va_end(args);
        }
        // A collapsible section (open by default); draw its rows only when it returns true
        static inline bool leaveHeader = false;
        static bool Section(const char* title)
        {
            auto p = ImGui::GetCursorScreenPos();
            float f = ImGui::GetFontSize();
            float w = std::min(ImGui::GetContentRegionAvail().x * 0.7f, std::max(f * 14, ImGui::CalcTextSize(title, nullptr, true).x + f * 3));
            auto draw = ImGui::GetWindowDrawList();
            float y = p.y + ImGui::GetFrameHeight();
            draw->AddQuadFilled(p, ImVec2(p.x + w, p.y), ImVec2(p.x + w + f, y), ImVec2(p.x, y), ImGui::GetColorU32(ImGuiCol_Text, 0.09f));
            draw->AddLine(ImVec2(p.x, y), ImVec2(p.x + ImGui::GetContentRegionAvail().x, y), ImGui::GetColorU32(ImGuiCol_Text, 0.22f));
            ImGui::PushStyleColor(ImGuiCol_Header, ImVec4(0, 0, 0, 0));
            ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));
            bool expanded = ImGui::CollapsingHeader(title, ImGuiTreeNodeFlags_DefaultOpen);
            ImGui::PopStyleColor(2);
            // The compact view starts with a row: a header has nothing to change
            if (leaveHeader && ImGui::IsItemFocused())
            {
                ImGui::SetKeyboardFocusHere();
                ImGui::GetCurrentContext()->NavMoveFlags &= ~ImGuiNavMoveFlags_Activate; // select, don't start typing
            }
            return expanded;
        }
        void Separator() { ImGui::Separator(); }
        // The details pane text for the last item while it is hovered or focused
        void Hint(const char* text)
        {
            if (!text || !*text) return;
            if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) hoverStatus = text;
            else if (ImGui::IsItemFocused()) status = text;
        }
        float LabelWidth() const { return labelWidth; }
        float ControlWidth() const { return controlWidth; }

    private:
        // One overlay draws at a time and one row is edited or copied at a time
        static inline char editText[128]{};
        static inline ImGuiID editing = 0, copied = 0;
        static inline double copiedAt = 0;
        ImVec2 start{};
        float labelWidth, controlWidth;
        std::string& status;
        std::string& hoverStatus;
    };

    // Each host owns a context. Every public entry point restores the previous context
    // so other mods using ImGui do not accidentally draw into ours.
    class Overlay
    {
    public:
        // Games may leave another rounding mode set (toward zero, for one); the CRT's number parsing expects the
        // default, so the overlay runs with round to nearest and gives the game its mode back
        struct Rounding
        {
            unsigned int previous = 0;
            Rounding() { _controlfp_s(&previous, 0, 0); unsigned int unused; _controlfp_s(&unused, _RC_NEAR, _MCW_RC); }
            ~Rounding() { unsigned int unused; _controlfp_s(&unused, previous & _MCW_RC, _MCW_RC); }
        };
        struct Scope
        {
            std::unique_lock<std::recursive_mutex> lock;
            Rounding rounding;
            ImGuiContext* previous;
            Scope(Overlay& o) : lock(o.mutex), previous(ImGui::GetCurrentContext()) { ImGui::SetCurrentContext(o.context); }
            // With a lock taken already (the window procedure's try, MessageGate)
            Scope(Overlay& o, std::unique_lock<std::recursive_mutex>&& taken) : lock(std::move(taken)), previous(ImGui::GetCurrentContext()) { ImGui::SetCurrentContext(o.context); }
            ~Scope() { ImGui::SetCurrentContext(previous); }
        };
        SettingsModel model;
        ImGuiContext* context = nullptr;
        HWND window = nullptr;
        HMODULE host = nullptr;
        int hotkey = VK_F10;
        bool hotkeyCtrl = true;     // the hotkey toggles only with Ctrl held
        std::string fallbackLanguage = "en";
        bool dark = true;
        // The game beside the options: its whole picture in a frame (true) or as it is, on the undarkened right side
        bool framed = false;
        // The overlay is a Supporter feature (Supporter.hpp): the token FusionFixHub keeps, checked at each open.
        // Builds with ASI_OVERLAY_NO_SUPPORTER_CHECK (development, automation) skip the check.
        std::filesystem::path supporterFile = supporter::DefaultFile();
        std::span<const std::string_view> supporterKeys = supporter::Keys;

        bool Initialize(HWND hwnd, HMODULE module)
        {
            if (context) return window == hwnd;
            auto previous = ImGui::GetCurrentContext();
            context = ImGui::CreateContext();
            Scope scope(*this);
            scope.previous = previous;
            window = hwnd;
            host = module;
            auto& io = ImGui::GetIO();
            io.IniFilename = nullptr;
            io.LogFilename = nullptr;
            io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard | ImGuiConfigFlags_NavEnableGamepad;
            io.ConfigFlags |= ImGuiConfigFlags_NoMouseCursorChange;
            io.ConfigDebugHighlightIdConflicts = false; // never show ImGui's programmer popups to players
            // Segoe UI covers the common European translations. ImGui 1.92 loads glyphs on demand.
            // Wine/Proton have no Segoe fonts: the embedded fallback font is used there.
            wchar_t system[MAX_PATH]{};
            GetWindowsDirectoryW(system, MAX_PATH);
            auto fontFile = [&](const wchar_t* name) { return std::wstring(system) + L"\\Fonts\\" + name; };
            auto exists = [](const std::wstring& file) { return GetFileAttributesW(file.c_str()) != INVALID_FILE_ATTRIBUTES; };
            auto segoe = fontFile(L"segoeui.ttf");
            auto symbols = fontFile(L"seguisym.ttf");
            ImFont* font = nullptr;
            if (exists(segoe))
                font = io.Fonts->AddFontFromFileTTF(asi_settings::text::Narrow(segoe).c_str(), 16.0f);
            if (font && exists(symbols))
            {
                // Segoe UI Symbol for the markers (●, ›) that Segoe UI lacks
                ImFontConfig merge;
                merge.MergeMode = true;
                io.Fonts->AddFontFromFileTTF(asi_settings::text::Narrow(symbols).c_str(), 16.0f, &merge);
            }
            if (!font)
            {
                ImFontConfig fallback;
                fallback.FontDataOwnedByAtlas = false;
                font = io.Fonts->AddFontFromMemoryTTF(const_cast<unsigned char*>(FallbackFont_data), FallbackFont_size, 16.0f, &fallback);
            }
            if (!font) io.Fonts->AddFontDefault();
            // A bad extension page must not stop the game: no asserts or tooltips, the overlay recovers the stack.
            io.ConfigErrorRecoveryEnableAssert = false;
            io.ConfigErrorRecoveryEnableTooltip = false;
            io.ConfigErrorRecoveryEnableDebugLog = true;   // ImGui wants one report: its own log, never shown to players
            if (!ImGui_ImplWin32_Init(hwnd)) { ImGui::DestroyContext(context); context = nullptr; return false; }
            return true;
        }

        void Shutdown()
        {
            if (!context) return;
            Scope scope(*this);
            SetOpen(false);
            ImGui_ImplWin32_Shutdown();
            if (scope.previous == context) scope.previous = nullptr;
            ImGui::DestroyContext(context);
            context = nullptr;
            window = nullptr;
        }

        bool IsOpen() const { return open; }
        // What the last open found: anything but Valid shows the Supporter panel instead of the settings
        supporter::Status SupporterStatus() const { return supporterStatus; }
        bool ShowsSupporterPanel() const { return open && supporterStatus != supporter::Status::Valid; }
        bool BlocksInput() const { return open || waitPadRelease || GetTickCount64() < releaseUntil; }
        // The theme follows the hub, which follows Windows' app theme; a host may set it (session only)
        void SetTheme(bool useDark) { Scope scope(*this); dark = useDark; themeSet = true; }
        // Opens a plugin's first page (or a page by id)
        void SelectPlugin(std::string_view id, std::string_view page = {})
        {
            Scope scope(*this);
            selected = "p:" + std::string(id) + ":" + std::string(page);
            selectFirstOfPlugin = page.empty();
        }

        // Opens an extension page by the id AddPage returned
        void SelectPage(int extension)
        {
            Scope scope(*this);
            selected = "x:" + std::to_string(extension);
            selectFirstOfPlugin = false;
            focusPage = true;
        }

        // ---- Extensions (overlay/readme.md, "Extending the overlay"): thread-safe, any time, this module's registry
        static int AddPage(std::string parent, std::string title, DrawFunction draw, double order = 0, DrawFunction details = {})
        {
            return Registry().AddPage(std::move(parent), std::move(title), std::move(draw), order, std::move(details));
        }
        static int AddFullPage(std::string parent, std::string title, DrawFunction draw, double order = 0)
        {
            return Registry().AddPage(std::move(parent), std::move(title), std::move(draw), order, {}, true);
        }
        static int AddRows(std::string plugin, std::string page, DrawFunction draw, Where where = Where::Bottom, std::string group = {}, double order = 0) { return Registry().AddRows(std::move(plugin), std::move(page), std::move(draw), where, std::move(group), order); }
        static int AddMenu(std::string menu, DrawFunction draw, double order = 0) { return Registry().AddMenu(std::move(menu), std::move(draw), order); }
        static bool Remove(int id) { return Registry().Remove(id); }

        void SetOpen(bool value)
        {
            if (!context || value == open) return;
            Scope scope(*this);
            open = value;
            edits.clear();
            if (open)
            {
                waitPadRelease = false;
#ifdef ASI_OVERLAY_NO_SUPPORTER_CHECK
                supporterStatus = supporter::Status::Valid;
#else
                supporterStatus = supporter::CheckFile(supporterFile, int64_t(std::time(nullptr)), supporterKeys);
#endif
                model.Discover(host, fallbackLanguage);
                layouts.clear();
                for (size_t i = 0; i < model.plugins.size(); ++i) layouts.push_back(model.Layout(i));
                if (!themeSet) dark = true;
                model.message.clear();
                GetClipCursor(&oldClip);
                GetCursorPos(&oldCursor);
                oldCapture = GetCapture();
                ReleaseCapture();
                ClipCursor(nullptr);
                // Do not modify ShowCursor's counter; ImGui draws the cursor itself.
                oldCursorShape = GetCursor();
                ImGui::GetIO().MouseDrawCursor = true;
                SetCursor(nullptr);
                firstFrame = true;
                compact = false;
            }
            else
            {
                pending.clear();
                ImGui::GetIO().MouseDrawCursor = false;
                ImGui::GetIO().ClearInputKeys();
                ImGui::GetIO().ClearInputMouse();
                ReleaseCapture();
                if (GetForegroundWindow() == window)
                {
                    if (oldCapture && IsWindow(oldCapture)) SetCapture(oldCapture);
                    ClipCursor(&oldClip);
                    SetCursorPos(oldCursor.x, oldCursor.y);
                }
                else ClipCursor(nullptr);
                SetCursor(oldCursorShape);
                // Consume opening/closing button edges rather than leaking them into the game.
                releaseUntil = GetTickCount64() + 200;
                waitPadRelease = padButtons != 0 || padCombo;
            }
        }

        // Call before the game's WndProc/raw-input handler. Never swallow window lifecycle messages. Never waits for
        // the overlay's lock (MessageGate.hpp): the D3D9 runtime calls the window procedure from the render thread's
        // Present on a fullscreen focus change, while that thread holds the lock in Present.
        bool Message(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp, LRESULT& result)
        {
            if (!context || hwnd != window) return false;
            std::unique_lock<std::recursive_mutex> taken;
            if (!gate.Enter(taken, msg, wp)) return false;
            Scope scope(*this, std::move(taken));
            // Ctrl from this window's own key messages as well as the keyboard's state
            if ((msg == WM_KEYDOWN || msg == WM_SYSKEYDOWN || msg == WM_KEYUP || msg == WM_SYSKEYUP) && (wp == VK_CONTROL || wp == VK_LCONTROL || wp == VK_RCONTROL))
                ctrlMessage = msg == WM_KEYDOWN || msg == WM_SYSKEYDOWN;
            if (msg == WM_KILLFOCUS)
                ctrlMessage = false;
            const bool ctrl = ctrlMessage || GetKeyState(VK_CONTROL) < 0;
            if ((msg == WM_KEYDOWN || msg == WM_SYSKEYDOWN) && wp == WPARAM(hotkey) && !(lp & (1LL << 30)) && (!hotkeyCtrl || ctrl))
            {
                SetOpen(!open);
                hotkeyConsumed = true;
                result = 0;
                return true;
            }
            // The hotkey's key up is swallowed only after its key down toggled the overlay
            bool hotkeyUp = (msg == WM_KEYUP || msg == WM_SYSKEYUP) && wp == WPARAM(hotkey) && std::exchange(hotkeyConsumed, false);
            if (msg == WM_KILLFOCUS || (msg == WM_ACTIVATEAPP && !wp)) SetOpen(false);
            if (!open)
            {
                if (hotkeyUp) { result = 0; return true; }
                return false;
            }
            // Ctrl went down before the overlay opened: the game also sees it released
            bool ctrlUp = (msg == WM_KEYUP || msg == WM_SYSKEYUP) && (wp == VK_CONTROL || wp == VK_LCONTROL || wp == VK_RCONTROL);
            // A lone Alt would toggle ImGui's menu layer (title bar close button), so a following
            // Enter/A closes the overlay; Alt+Tab returns trigger it too. The UI has no Alt shortcuts.
            bool alt = (msg == WM_SYSKEYDOWN || msg == WM_SYSKEYUP || msg == WM_KEYDOWN || msg == WM_KEYUP) && (wp == VK_MENU || wp == VK_LMENU || wp == VK_RMENU);
            if (!alt) ImGui_ImplWin32_WndProcHandler(hwnd, msg, wp, lp);
            if (msg == WM_MOUSEWHEEL || msg == WM_MOUSEHWHEEL) legacyWheel = true;
            if (msg == WM_INPUT) RawMouse(lp);
            if (msg == WM_SETCURSOR && LOWORD(lp) == HTCLIENT) { SetCursor(nullptr); result = TRUE; return true; }
            if (((msg >= WM_KEYFIRST && msg <= WM_KEYLAST) || (msg >= WM_MOUSEFIRST && msg <= WM_MOUSELAST) || msg == WM_INPUT) && !ctrlUp)
            {
                result = msg == WM_INPUT ? DefWindowProcW(hwnd, msg, wp, lp) : 0;
                return true;
            }
            return false;
        }

        // Games registering raw mouse input with RIDEV_NOLEGACY (Max Payne 3) never receive
        // WM_xBUTTON messages. Read buttons/wheel from the raw packet; ImGui ignores duplicate
        // button states, and the wheel is only used when the window gets no legacy wheel messages.
        void RawMouse(LPARAM lp)
        {
            RAWINPUT raw{};
            UINT size = sizeof(raw);
            if (GetRawInputData(HRAWINPUT(lp), RID_INPUT, &raw, &size, sizeof(RAWINPUTHEADER)) == UINT(-1) || raw.header.dwType != RIM_TYPEMOUSE) return;
            auto& io = ImGui::GetIO();
            auto flags = raw.data.mouse.usButtonFlags;
            const USHORT down[] = { RI_MOUSE_LEFT_BUTTON_DOWN, RI_MOUSE_RIGHT_BUTTON_DOWN, RI_MOUSE_MIDDLE_BUTTON_DOWN };
            const USHORT up[] = { RI_MOUSE_LEFT_BUTTON_UP, RI_MOUSE_RIGHT_BUTTON_UP, RI_MOUSE_MIDDLE_BUTTON_UP };
            for (int i = 0; i < 3; ++i)
            {
                if (flags & down[i]) io.AddMouseButtonEvent(i, true);
                if (flags & up[i]) io.AddMouseButtonEvent(i, false);
            }
            if ((flags & RI_MOUSE_WHEEL) && !legacyWheel) io.AddMouseWheelEvent(0, float(SHORT(raw.data.mouse.usButtonData)) / WHEEL_DELTA);
        }

        // Hosts whose game owns the mouse through DirectInput (exclusive/foreground cooperative levels
        // suppress window mouse messages) feed buttons and wheel steps from the game's device reads.
        void MouseButton(int button, bool down)
        {
            if (!context || !open) return;
            Scope scope(*this);
            ImGui::GetIO().AddMouseButtonEvent(button, down);
        }
        void MouseWheel(float steps)
        {
            if (!context || !open || steps == 0) return;
            Scope scope(*this);
            ImGui::GetIO().AddMouseWheelEvent(0, steps);
        }

        // PS2-style mapped pad after the game's DirectInput/XInput mapper, before game consumers.
        // For other games call Gamepad with their normalized button state.
        void Gamepad(uint16_t buttons, int8_t x = 0, int8_t y = 0)
        {
            if (!context) return;
            Scope scope(*this);
            bool combo = (buttons & 0x9) == 0x9; // Select + Start
            if (combo && !padCombo && GetForegroundWindow() == window) SetOpen(!open);
            padCombo = combo;
            if (!open && buttons == 0 && std::abs(int(x)) < 24 && std::abs(int(y)) < 24) waitPadRelease = false;
            padButtons = combo ? 0 : buttons;
            padX = x; padY = y;
        }

        void NewFrame(float framebufferWidth = 0, float framebufferHeight = 0, bool scaledBackend = false)
        {
            // A focus loss the window procedure couldn't act on (the lock was busy here)
            if (gate.TakePendingClose()) SetOpen(false);
            for (auto& p : model.plugins) if (p.module == host)
            {
                std::string language;
                if (SettingsModel::Read(p.api, "MAIN.TextLanguage", language))
                {
                    if (language == "auto" || language.empty()) language = fallbackLanguage;
                    if (language != model.language) model.SetLanguage(language);
                }
            }
            ImGui_ImplWin32_NewFrame();
            auto& frameIO = ImGui::GetIO();
            frameIO.DisplayFramebufferScale = scaledBackend && frameIO.DisplaySize.x > 0 && frameIO.DisplaySize.y > 0
                ? ImVec2(framebufferWidth / frameIO.DisplaySize.x, framebufferHeight / frameIO.DisplaySize.y) : ImVec2(1, 1);
            // Only supply the game's pad when it has activity; the Win32 backend handles ordinary XInput otherwise.
            if (padButtons || padX || padY || hadMappedPad)
            {
                auto& io = ImGui::GetIO();
                io.BackendFlags |= ImGuiBackendFlags_HasGamepad;
                auto button = [&](ImGuiKey key, uint16_t mask) { io.AddKeyEvent(key, (padButtons & mask) != 0); };
                button(ImGuiKey_GamepadDpadUp, 0x10); button(ImGuiKey_GamepadDpadRight, 0x20);
                button(ImGuiKey_GamepadDpadDown, 0x40); button(ImGuiKey_GamepadDpadLeft, 0x80);
                button(ImGuiKey_GamepadFaceUp, 0x1000); button(ImGuiKey_GamepadFaceRight, 0x2000);
                button(ImGuiKey_GamepadFaceDown, 0x4000); button(ImGuiKey_GamepadFaceLeft, 0x8000);
                button(ImGuiKey_GamepadL3, 0x2); button(ImGuiKey_GamepadR3, 0x4);
                button(ImGuiKey_GamepadL2, 0x100); button(ImGuiKey_GamepadR2, 0x200);
                button(ImGuiKey_GamepadL1, 0x400); button(ImGuiKey_GamepadR1, 0x800);
                auto axis = [&](ImGuiKey key, int value) { float f = std::clamp((value - 24) / 103.0f, 0.0f, 1.0f); io.AddKeyAnalogEvent(key, f > 0, f); };
                axis(ImGuiKey_GamepadLStickLeft, -int(padX)); axis(ImGuiKey_GamepadLStickRight, padX);
                axis(ImGuiKey_GamepadLStickUp, -int(padY)); axis(ImGuiKey_GamepadLStickDown, padY);
                hadMappedPad = padButtons || padX || padY;
            }
            auto scale = std::clamp(ImGui_ImplWin32_GetDpiScaleForHwnd(window), 1.0f, 3.0f);
            scale = std::clamp(std::max(scale, frameIO.DisplaySize.y / 900.0f), 0.75f,
                std::max(0.75f, std::min(frameIO.DisplaySize.y / 615.0f, frameIO.DisplaySize.x / 1040.0f)));
            if (scale != uiScale || styleDark != dark)
            {
                ImGui::GetStyle() = ImGuiStyle();
                if (dark) ImGui::StyleColorsDark(); else ImGui::StyleColorsLight();
                auto& style = ImGui::GetStyle();
                style.FramePadding = ImVec2(8, 8);
                style.ItemSpacing = ImVec2(8, 3);
                style.WindowBorderSize = 0;
                style.ScrollbarSize = 6;
                style.ScrollbarRounding = 0;
                style.Colors[ImGuiCol_WindowBg] = dark ? ImVec4(0.023f, 0.032f, 0.043f, 0.88f) : ImVec4(0.95f, 0.96f, 0.97f, 0.91f);
                style.Colors[ImGuiCol_MenuBarBg] = ImVec4(0, 0, 0, 0);
                style.Colors[ImGuiCol_TextDisabled] = dark ? ImVec4(0.67f, 0.71f, 0.74f, 1) : ImVec4(0.28f, 0.32f, 0.35f, 1);
                for (auto color : { ImGuiCol_Button, ImGuiCol_FrameBg, ImGuiCol_Header })
                {
                    auto ink = style.Colors[ImGuiCol_Text];
                    ink.w = 0.08f;
                    style.Colors[color] = ink;
                    ink.w = 0.17f;
                    style.Colors[color + 1] = ink;
                    ink.w = 0.27f;
                    style.Colors[color + 2] = ink;
                }
                style.Colors[ImGuiCol_TitleBgActive] = dark ? ImVec4(0.13f, 0.16f, 0.18f, 1) : ImVec4(0.81f, 0.84f, 0.87f, 1);
                style.Colors[ImGuiCol_NavCursor] = style.Colors[ImGuiCol_TextDisabled];
                style.Colors[ImGuiCol_PopupBg].w = 1;
                style.ScaleAllSizes(scale);
                style.FontScaleDpi = scale;
                uiScale = scale; styleDark = dark;
            }
            // Navigation can consume Back and dismiss a popup during NewFrame.
            bool consumed = ImGui::GetCurrentContext()->OpenPopupStack.Size != 0 || ImGui::IsAnyItemActive();
            ImGui::NewFrame();
            Draw(consumed);
            ImGui::Render();
        }

        // The official DX9 backend has no framebuffer-scale support. Scale this frame's
        // geometry before handing it to the unmodified backend, keeping input in client coordinates.
        static void ScaleD3D9DrawData(ImDrawData* data, float width, float height)
        {
            if (!data || data->DisplaySize.x <= 0 || data->DisplaySize.y <= 0) return;
            ImVec2 factor(width / data->DisplaySize.x, height / data->DisplaySize.y);
            if (factor.x == 1 && factor.y == 1) return;
            for (auto list : data->CmdLists)
            {
                for (auto& vertex : list->VtxBuffer) { vertex.pos.x *= factor.x; vertex.pos.y *= factor.y; }
                for (auto& command : list->CmdBuffer)
                {
                    command.ClipRect.x *= factor.x; command.ClipRect.z *= factor.x;
                    command.ClipRect.y *= factor.y; command.ClipRect.w *= factor.y;
                }
            }
            data->DisplaySize = ImVec2(width, height);
            data->DisplayPos.x *= factor.x; data->DisplayPos.y *= factor.y;
        }

        // The game's picture in the right column: the renderer copies the frame before NewFrame() while this is true
        bool WantsPicture() const { return framed && !compact && open && supporterStatus == supporter::Status::Valid; }
        // That copy, without alpha. Set pictureOpaque when the copy has alpha: a draw callback that turns blending off
        ImTextureID picture = ImTextureID_Invalid;
        ImDrawCallback pictureOpaque = nullptr;

    private:
        // The undarkened area of the last frame: its left and top edge and the top of the text under it
        ImVec4 opening{};
        std::recursive_mutex mutex;
        MessageGate gate{ mutex };
        std::atomic<bool> open = false;
        bool ctrlMessage = false;
        std::atomic<bool> waitPadRelease = false;
        std::atomic<supporter::Status> supporterStatus = supporter::Status::Missing;
        bool hotkeyConsumed = false;
        bool usingPad = false;
        bool firstFrame = false, legacyWheel = false, padCombo = false, hadMappedPad = false, styleDark = true, themeSet = false;
        uint16_t padButtons = 0;
        int8_t padX = 0, padY = 0;
        std::atomic<ULONGLONG> releaseUntil = 0;
        float uiScale = 0;
        RECT oldClip{};
        POINT oldCursor{};
        HWND oldCapture = nullptr;
        HCURSOR oldCursorShape = nullptr;
        std::vector<Change> pending;
        std::map<std::string, std::string> edits;
        std::vector<std::vector<PageView>> layouts;    // per plugin, made when the overlay opens

        // The page shown: "p:<plugin id>:<page id>" or "x:<extension id>"
        std::string selected;
        // Compact: only the focused row, in the corner, so the game can be watched while a value changes
        bool compact = false, focusPage = false;
        ImGuiWindow* pageWindow = nullptr;
        bool selectFirstOfPlugin = false, showIds = false, focusSearch = false, collapseAll = false, expandAll = false;
        char search[128] = {};
        std::string status, hoverStatus;               // the details pane: the focused or hovered item's text
        std::string presetName;
        bool openConfirmation = false;
        static constexpr ImGuiID KeyOwner = 0x46464F56; // the overlay's own pad buttons (X reset, LB/RB pages)

        const asi_settings::LoadedPlugin& Plugin(int i) const { return model.plugins[size_t(i)]; }
        std::string Name(int i) const { return Plugin(i).file.texts.Resolve(Plugin(i).file.description.name); }
        std::string Text(int i, const std::string& text) const { return Plugin(i).file.texts.Resolve(text); }

        // "Fusion Fix — Grand Theft Auto IV (Ctrl+F10)": the host plugin, the game of the running exe, the hotkey
        std::string Title() const
        {
            std::string name = "Settings", game;
            for (size_t i = 0; i < model.plugins.size(); ++i)
            {
                if (model.plugins[i].module != host) continue;
                name = Name(int(i));
                wchar_t exe[MAX_PATH * 4] = {};
                GetModuleFileNameW(nullptr, exe, DWORD(std::size(exe)));
                auto file = asi_settings::text::Narrow(std::filesystem::path(exe).filename().wstring());
                for (auto& g : model.plugins[i].file.description.games)
                {
                    if (game.empty()) game = g.name;
                    for (auto& e : g.exe)
                        if (asi_settings::text::IEquals(asi_settings::text::Narrow(std::filesystem::path(asi_settings::text::Widen(e.path)).filename().wstring()), file))
                            game = g.name;
                }
            }
            return name + (game.empty() ? "" : " \xE2\x80\x94 " + game) + " (" + KeyName() + ")";
        }

        std::string KeyName() const
        {
            std::string prefix = hotkeyCtrl ? "Ctrl+" : "";
            wchar_t key[64] = {};
            UINT scan = MapVirtualKeyW(UINT(hotkey), MAPVK_VK_TO_VSC);
            if (!scan || !GetKeyNameTextW(LONG(scan << 16), key, int(std::size(key))))
                return prefix + "key " + std::to_string(hotkey);
            return prefix + asi_settings::text::Narrow(key);
        }

        // ---- Details pane: the hovered item's text, else the focused one's (pad and keyboard)

        void Hint(const std::string& text)
        {
            if (text.empty()) return;
            if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) hoverStatus = text;
            else if (ImGui::IsItemFocused()) status = text;
        }

        float LabelWidth() const { return std::max(ImGui::GetContentRegionAvail().x - ControlWidth(), 120.0f * uiScale); }
        float ControlWidth() const { return std::clamp(ImGui::GetContentRegionAvail().x * 0.42f, 160.0f * uiScale, 340.0f * uiScale); }

        // ---- Presets: one combo per plugin, a confirmation lists the changes (SPEC.md, Presets)

        void PresetRow(int plugin)
        {
            // One preset only: the first that matches, as the hub and the game menus show it (identical presets can match together)
            auto preset = model.CurrentPreset(size_t(plugin));
            if (!preset) return;
            int matched = int(*preset);
            static const std::vector<std::string> names{ "Vanilla", "Recommended", "Enhanced" };
            OverlayUI ui(LabelWidth() - ImGui::GetFontSize(), ControlWidth(), status, hoverStatus);
            if (ui.Combo("Preset", matched, names, "Review changes before applying a preset. Custom means no preset matches.", "Custom"))
            {
                pending = model.PresetChanges(matched, plugin);
                presetName = names[matched];
                openConfirmation = true;
            }
        }

        void Confirmation()
        {
            if (openConfirmation) { ImGui::OpenPopup("Apply changes?"); openConfirmation = false; }
            ImGui::SetNextWindowSize(ImVec2(std::min(620.0f * uiScale, ImGui::GetIO().DisplaySize.x - 32), 0), ImGuiCond_Always);
            if (!ImGui::BeginPopupModal("Apply changes?", nullptr, ImGuiWindowFlags_AlwaysAutoResize)) return;
            ImGui::Text("%s: %zu change%s", presetName.c_str(), pending.size(), pending.size() == 1 ? "" : "s");
            if (!pending.empty())
            {
                float height = std::min(ImGui::GetTextLineHeightWithSpacing() * float(pending.size() + 1) + 4, ImGui::GetIO().DisplaySize.y * 0.5f);
                if (ImGui::BeginTable("changes", 3, ImGuiTableFlags_RowBg | ImGuiTableFlags_ScrollY | ImGuiTableFlags_SizingStretchProp, ImVec2(0, height)))
                {
                    ImGui::TableSetupScrollFreeze(0, 1);
                    ImGui::TableSetupColumn("Setting"); ImGui::TableSetupColumn("From"); ImGui::TableSetupColumn("To");
                    ImGui::TableHeadersRow();
                    for (auto& change : pending)
                    {
                        ImGui::TableNextRow();
                        ImGui::TableNextColumn(); ImGui::TextUnformatted(change.label.c_str());
                        if (ImGui::IsItemHovered() && !change.description.empty()) ImGui::SetTooltip("%s", change.description.c_str());
                        if (change.restart) { ImGui::SameLine(); ImGui::TextDisabled("R"); }
                        ImGui::TableNextColumn(); ImGui::TextUnformatted(change.beforeText.c_str());
                        ImGui::TableNextColumn(); ImGui::TextUnformatted(change.afterText.c_str());
                    }
                    ImGui::EndTable();
                }
            }
            else ImGui::TextDisabled("These values are already selected.");
            if (ImGui::Button("Apply")) { model.Apply(pending); pending.clear(); ImGui::CloseCurrentPopup(); }
            ImGui::SameLine();
            if (ImGui::Button("Cancel") || ImGui::IsKeyPressed(ImGuiKey_Escape) || ImGui::IsKeyPressed(ImGuiKey_GamepadFaceRight)) { pending.clear(); ImGui::CloseCurrentPopup(); }
            ImGui::SetItemDefaultFocus();
            ImGui::EndPopup();
        }

        // ---- One setting, one line: label and markers left, control right

        void Reset(int index, const asi_settings::Setting& s)
        {
            if (s.HasValue()) model.Set(size_t(index), s, asi_settings::detail::JsonToText(s.defaultValue));
        }

        void Row(int index, const asi_settings::Setting& s, const std::vector<asi_settings::Slot>& values, bool tierTag)
        {
            auto& p = Plugin(index);
            using Type = asi_settings::Type;
            std::string value, stored;
            bool hasValue = s.HasValue() && SettingsModel::Read(p.api, s.id, value);
            if (hasValue && !model.Stored(size_t(index), s, stored)) stored = value;
            bool hidden = !SettingsModel::Condition(s.visibleIf, values) || SettingsModel::Hidden(p.api, s);
            // File-only settings are shown read-only, as in the hub: they're changed in the settings file
            bool fileOnly = s.visibility == "file";
            bool enabled = !hidden && !fileOnly && SettingsModel::Condition(s.enabledIf, values) && (!s.HasValue() || hasValue);
            auto label = Text(index, s.label.empty() ? s.id : s.label);
            auto key = p.file.id + ":" + s.id;
            bool restartPending = model.restartChanges.count(key) != 0;
            auto display = [&](const std::string& v) { return model.Display(size_t(index), s, v); };

            // What the details pane says for this row
            std::string info = Text(index, s.description);
            if (hasValue && display(stored) != display(value))
                info = "Saved: " + display(stored) + ", running: " + display(value) + " (the saved choice can't be used now). " + info;
            if (hidden) info = "Not used now. " + info;
            if (s.apply == "restart") info += restartPending ? "  [restart to apply]" : "  [after restart]";
            info += "  (" + s.id + ")";

            if (hasValue) info += "\n\nDefault: " + display(asi_settings::detail::JsonToText(s.defaultValue));
            if (fileOnly) info += "\nEdit in the settings file only.";
            std::string tag = fileOnly ? "file" : !tierTag ? "" : s.compatibility ? "compat" : !s.InMenu() ? "adv" : "";
            if (!tag.empty()) label += "   " + tag;
            if (s.apply == "restart") label += restartPending ? "   R!" : "   R";
            info = Text(index, s.label.empty() ? s.id : s.label) + "\n\n" + info;
            if (showIds) label += "   " + s.id;
            ImGui::PushID(s.id.c_str());
            auto rowStart = ImGui::GetCursorScreenPos();
            float f = ImGui::GetFontSize();
            OverlayUI ui(LabelWidth() - f, ControlWidth(), status, hoverStatus);
            if (hasValue && !SettingsModel::IsDefault(s, stored))
            {
                float x = rowStart.x + ImGui::GetContentRegionAvail().x - f * 0.48f;
                float y = rowStart.y + ImGui::GetFrameHeight() / 2;
                float r = f * 0.25f;
                ImGui::GetWindowDrawList()->AddQuadFilled(ImVec2(x - r, y), ImVec2(x, y - r), ImVec2(x + r, y), ImVec2(x, y + r), ImGui::GetColorU32(ImGuiCol_Text));
                info += "   (modified)";
            }
            ImGui::BeginDisabled(!enabled);
            auto commit = [&](const std::string& v) { model.Set(size_t(index), s, v); };
            if (s.type == Type::Bool)
            {
                int b = 0;
                asi_settings::detail::ParseBool(stored, b);
                bool checked = b != 0;
                if (ui.Toggle(label.c_str(), checked, info.c_str())) commit(checked ? "1" : "0");
            }
            else if (s.type == Type::Choice || s.dynamic)
            {
                auto choices = SettingsModel::Choices(p.api, s);
                int current = -1;
                std::vector<std::string> names;
                for (auto& c : choices)
                {
                    if (asi_settings::detail::JsonEquals(c.value, stored, !s.StringValued())) current = int(names.size());
                    names.push_back(c.label.empty() ? asi_settings::detail::JsonToText(c.value) : Text(index, c.label));
                }
                if (ui.Combo(label.c_str(), current, names, info.c_str(), display(stored).c_str()))
                    commit(asi_settings::detail::JsonToText(choices[current].value));
            }
            else if (s.type == Type::Int || s.type == Type::Float)
            {
                ui.Label(label.c_str());
                auto& edit = edits[key];
                double number = std::strtod(edit.empty() ? value.c_str() : edit.c_str(), nullptr);
                // Decimals: the description's, else as many as the step needs (1 -> "25", 0.05 -> "0.25"), else 2
                int decimals = s.decimals;
                if (decimals < 0 && s.step && *s.step > 0) { decimals = 0; for (double f = *s.step; decimals < 4 && std::abs(f - std::round(f)) > 1e-6; f *= 10) ++decimals; }
                std::string unit;
                for (char c : s.unit) { unit += c; if (c == '%') unit += '%'; }
                auto format = (s.type == Type::Int ? std::string("%.0f") : "%." + std::to_string(decimals < 0 ? 2 : decimals) + "f") + (unit.empty() ? "" : " " + unit);
                bool changed;
                if (s.min && s.max) changed = ui.Track(ImGuiDataType_Double, number, *s.min, *s.max, format.c_str());
                else changed = ImGui::DragScalar("##value", ImGuiDataType_Double, &number, float(s.step.value_or(s.type == Type::Int ? 1.0 : 0.01)), s.min ? &*s.min : nullptr, s.max ? &*s.max : nullptr, format.c_str());
                int direction = OverlayUI::Direction();
                if (direction) number += direction * s.step.value_or(s.type == Type::Int ? 1.0 : 0.01);
                if (changed || direction)
                {
                    if (s.step && *s.step > 0) number = s.min.value_or(0) + std::round((number - s.min.value_or(0)) / *s.step) * *s.step;
                    if (s.min) number = std::max(number, *s.min);
                    if (s.max) number = std::min(number, *s.max);
                    if (s.type == Type::Int) number = std::round(number);
                    edit = asi_settings::text::FormatNumber(number);
                }
                // Saved when the edit ends, not once per drag frame
                if ((direction || ImGui::IsItemDeactivatedAfterEdit()) && !edit.empty()) { commit(edit); edit.clear(); }
                else if (!ImGui::IsItemActive()) edit.clear();
                ui.End(info.c_str(), changed);
            }
            else if (s.type == Type::Action)
            {
                if (ui.Button(label.c_str(), info.c_str()) && OVERLAY_HAS(p.api, Invoke))
                    if (p.api->Invoke(s.id.c_str()) < 0) model.message = label + ": refused.";
            }
            else if (s.type == Type::Info)
            {
                ui.Value(label.c_str(), value, info.c_str());
            }
            else
            {
                // Text-like values: kept as typed while editing, saved on Enter or when the field is left
                if (!edits.count(key)) edits[key] = value;
                ui.Label(label.c_str());
                auto& edit = edits[key];
                std::vector<char> buffer(4097, 0);
                std::memcpy(buffer.data(), edit.data(), std::min(edit.size(), buffer.size() - 1));
                bool enter = ImGui::InputText("##value", buffer.data(), s.maxLength > 0 ? std::min<size_t>(s.maxLength + 1, buffer.size()) : buffer.size(), ImGuiInputTextFlags_EnterReturnsTrue);
                edit = buffer.data();
                if (enter || ImGui::IsItemDeactivatedAfterEdit()) { commit(edit); edits.erase(key); }
                else if (!ImGui::IsItemActive()) edits.erase(key);
                ui.End(info.c_str(), enter);
            }
            ImGui::EndDisabled();
            Hint(info);
            bool controlFocused = ImGui::IsItemFocused();

            // Delete resets the focused setting (not while typing into it); X also resets
            if (controlFocused && enabled && !ImGui::IsItemActive() && (ImGui::IsKeyPressed(ImGuiKey_Delete, false) || ImGui::IsKeyPressed(ImGuiKey_GamepadFaceLeft, ImGuiInputFlags_None, KeyOwner))) Reset(index, s);

            // The context menu: right-click anywhere on the row, or the pad's Y on its control (ImGui's own)
            ImVec2 rowEnd(ImGui::GetWindowPos().x + ImGui::GetWindowContentRegionMax().x, ImGui::GetItemRectMax().y);
            if (ImGui::IsWindowHovered() && ImGui::IsMouseHoveringRect(rowStart, rowEnd) && ImGui::IsMouseReleased(ImGuiMouseButton_Right)) ImGui::OpenPopup("row");
            if (controlFocused && ImGui::IsKeyPressed(ImGuiKey_GamepadFaceUp, false)) ImGui::OpenPopup("row");
            if (ImGui::BeginPopupContextItem("row"))
            {
                ImGui::TextDisabled("%s", s.id.c_str());
                ImGui::Separator();
                if (ImGui::MenuItem("Reset to default", "Del / X", false, s.HasValue() && enabled)) Reset(index, s);
                if (ImGui::MenuItem("Copy id")) ImGui::SetClipboardText(s.id.c_str());
                if (hasValue && ImGui::MenuItem("Copy value")) ImGui::SetClipboardText(stored.c_str());
                // Special and suggested values of free-form settings
                if ((!s.special.empty() || !s.suggestions.empty()) && s.type != Type::Choice && !s.dynamic && enabled)
                {
                    ImGui::Separator();
                    for (auto list : { &s.special, &s.suggestions })
                        for (auto& c : *list)
                        {
                            auto v = asi_settings::detail::JsonToText(c.value);
                            if (ImGui::MenuItem((c.label.empty() ? v : Text(index, c.label)).c_str(), nullptr, v == stored)) commit(v);
                        }
                }
                ImGui::EndPopup();
            }
            ImGui::PopID();
        }

        // ---- Pages

        bool Visible(int index, const asi_settings::Setting& s) const { return model.Matches(size_t(index), s, search); }

        void Rows(const std::vector<Extension>& rows, int plugin, const PageView& page, Where where, const std::string& group = {})
        {
            for (auto& e : rows)
                if (e.plugin == Plugin(plugin).file.id && e.page == page.id && e.where == where && (group.empty() || asi_settings::text::IEquals(e.group, group)))
                    RunExtension(e);
        }

        void Page(int index, const PageView& page)
        {
            auto values = model.Snapshot(size_t(index));
            auto rows = Registry().List(Extension::Kind::Rows);
            Rows(rows, index, page, Where::Top);
            for (auto& group : page.groups)
            {
                size_t count = 0;
                for (auto s : group.settings) count += Visible(index, *s);
                if (!count) continue;
                Rows(rows, index, page, Where::BeforeGroup, group.title);
                bool openGroup = true;
                if (!group.title.empty())
                {
                    if (collapseAll) ImGui::SetNextItemOpen(false); else if (expandAll) ImGui::SetNextItemOpen(true);
                    openGroup = OverlayUI::Section((group.title + "  (" + std::to_string(count) + ")###" + group.title).c_str());
                }
                if (openGroup)
                {
                    ImGui::PushID(group.title.c_str());
                    for (auto s : group.settings) if (Visible(index, *s)) Row(index, *s, values, false);
                    ImGui::PopID();
                }
                Rows(rows, index, page, Where::AfterGroup, group.title);
            }
            Rows(rows, index, page, Where::Bottom);
        }

        // Search results: every plugin, every tier
        void Results()
        {
            size_t found = 0;
            for (int i = 0; i < int(model.plugins.size()); ++i)
            {
                std::vector<const asi_settings::Setting*> hits;
                for (auto& page : layouts[size_t(i)]) for (auto& g : page.groups) for (auto s : g.settings) if (Visible(i, *s)) hits.push_back(s);
                if (hits.empty()) continue;
                found += hits.size();
                ImGui::PushID(i);
                if (OverlayUI::Section((Name(i) + "  (" + std::to_string(hits.size()) + ")").c_str()))
                {
                    auto values = model.Snapshot(size_t(i));
                    for (auto s : hits) Row(i, *s, values, true);
                }
                ImGui::PopID();
            }
            if (!found) ImGui::TextDisabled("Nothing matches \"%s\".", search);
        }

        // ---- Extensions: run inside the overlay's frame; a throwing (or crashing) one is switched off with a note

        struct Call { const DrawFunction* draw; OverlayUI* ui; std::string error; };
        static void Invoke(void* context)
        {
            auto call = static_cast<Call*>(context);
            try { (*call->draw)(*call->ui); }
            catch (const std::exception& e) { call->error = *e.what() ? e.what() : "exception"; }
            catch (...) { call->error = "exception"; }
        }
        static bool Guarded(void (*function)(void*), void* context)
        {
            __try { function(context); return true; }
            __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
        }

        void RunExtension(const Extension& e, bool details = false)
        {
            ImGui::PushID(e.id);
            if (!e.error.empty())
                ImGui::TextColored(ImVec4(1, 0.45f, 0.35f, 1), "Switched off after an error: %s", e.error.c_str());
            else if (e.draw)
            {
                OverlayUI ui(LabelWidth(), ControlWidth(), status, hoverStatus);
                Call call{ details ? &e.details : &e.draw, &ui, {} };
                ImGuiErrorRecoveryState state;
                ImGui::ErrorRecoveryStoreState(&state);
                if (!Guarded(Invoke, &call)) call.error = "crashed";
                ImGui::ErrorRecoveryTryToRecoverState(&state);
                if (!call.error.empty()) Registry().Fail(e.id, call.error);
            }
            ImGui::PopID();
        }

        struct Tab
        {
            std::string title, key;
            int plugin = -1;
            const PageView* page = nullptr;
            const Extension* extension = nullptr;
        };
        struct Category
        {
            std::string title;
            std::vector<Tab> tabs;
        };

        std::vector<Category> Categories(const std::vector<Extension>& pages) const
        {
            std::vector<Category> result;
            std::map<std::string, size_t> byId;
            for (int i = 0; i < int(model.plugins.size()); ++i)
            {
                auto& id = Plugin(i).file.id;
                byId[id] = result.size();
                result.push_back({ Name(i), {} });
                for (auto& page : layouts[i])
                    result.back().tabs.push_back({ page.title, "p:" + id + ":" + page.id, i, &page });
            }
            for (auto& e : pages)
            {
                auto [it, added] = byId.emplace(e.parent, result.size());
                if (added) result.push_back({ e.parent, {} });
                result[it->second].tabs.push_back({ e.title, "x:" + std::to_string(e.id), -1, nullptr, &e });
            }
            std::erase_if(result, [](auto& c) { return c.tabs.empty(); });
            return result;
        }

        // A sliding range keeps the active tab visible even with many plugins or long translations.
        template<typename T>
        int Strip(const std::vector<T>& tabs, int active, int step, const char* left, const char* right, bool primary)
        {
            ImGui::PushID(primary ? "categories" : "pages");
            int count = int(tabs.size());
            float f = ImGui::GetFontSize();
            float width = ImGui::GetContentRegionAvail().x;
            float edge = 3.5f * f;
            float height = ImGui::GetFrameHeight();
            int visible = std::clamp(int((width - edge * 2) / (f * 11)), 1, count);
            int first = std::clamp(active - visible / 2, 0, count - visible);
            float slot = (width - edge * 2) / visible;
            auto draw = ImGui::GetWindowDrawList();
            auto origin = ImGui::GetCursorScreenPos();
            if (ImGui::Button(left, ImVec2(edge, height))) step = -1;
            for (int i = first; i < first + visible; ++i)
            {
                ImGui::SameLine(0, 0);
                ImGui::PushID(i);
                auto p = ImGui::GetCursorScreenPos();
                ImVec2 end(p.x + slot, p.y + height);
                bool hit = ImGui::InvisibleButton("tab", ImVec2(slot, height));
                bool hover = ImGui::IsItemHovered();
                if (hit) active = i;
                if (i == active || hover)
                {
                    auto clear = ImGui::GetColorU32(ImGuiCol_Text, 0);
                    auto glow = ImGui::GetColorU32(ImGuiCol_Text, 0.16f);
                    draw->AddRectFilledMultiColor(p, end, clear, clear, glow, glow);
                    draw->AddLine(ImVec2(p.x, end.y), end, ImGui::GetColorU32(ImGuiCol_Text), f * 0.11f);
                }
                draw->AddLine(ImVec2(p.x, p.y + 4), ImVec2(p.x, end.y - 4), ImGui::GetColorU32(ImGuiCol_Text, 0.24f));
                ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyleColorVec4(i == active || hover ? ImGuiCol_Text : ImGuiCol_TextDisabled));
                auto text = tabs[i].title.c_str();
                ImGui::RenderTextClipped(ImVec2(p.x + 5, p.y), ImVec2(end.x - 5, end.y), text, nullptr, nullptr, ImVec2(0.5f, 0.5f));
                if (hover && ImGui::CalcTextSize(text).x > slot - 10) ImGui::SetTooltip("%s", text);
                ImGui::PopStyleColor();
                ImGui::PopID();
            }
            ImGui::SameLine(0, 0);
            if (ImGui::Button(right, ImVec2(edge, height))) step = 1;
            draw->AddLine(ImVec2(origin.x, origin.y + height), ImVec2(origin.x + width, origin.y + height), ImGui::GetColorU32(ImGuiCol_Text, 0.27f));
            ImGui::PopID();
            return (active + count + step) % count;
        }

        void MenuBar(float margin, float width, float f)
        {
            if (!ImGui::BeginMenuBar()) return;
            ImGui::PushFont(nullptr, 23.0f);
            ImGui::TextUnformatted("O P T I O N S");
            ImGui::PopFont();
            ImGui::Dummy(ImVec2(ImGui::GetFontSize(), 1));
            if (ImGui::BeginMenu("View"))
            {
                ImGui::MenuItem("Show ids", nullptr, &showIds);
                if (ImGui::MenuItem("Expand all groups")) expandAll = true;
                if (ImGui::MenuItem("Collapse all groups")) collapseAll = true;
                ImGui::Separator();
                if (ImGui::MenuItem("Game beside the options", nullptr, !framed)) framed = false;
                if (ImGui::MenuItem("Game in a frame", nullptr, framed)) framed = true;
                ImGui::Separator();
                if (ImGui::MenuItem("Dark", nullptr, dark)) { dark = true; themeSet = true; }
                if (ImGui::MenuItem("Light", nullptr, !dark)) { dark = false; themeSet = true; }
                ImGui::EndMenu();
            }
            // Menus of extensions, merged by name, in their order
            auto menus = Registry().List(Extension::Kind::Menu);
            std::vector<std::string> names;
            for (auto& m : menus) if (std::find(names.begin(), names.end(), m.title) == names.end()) names.push_back(m.title);
            for (auto& name : names)
            {
                if (!ImGui::BeginMenu(name.c_str())) continue;
                for (auto& m : menus) if (m.title == name) RunExtension(m);
                ImGui::EndMenu();
            }
            ImGui::SetCursorPosX(std::max(ImGui::GetCursorPosX(), width - f * 18 + margin));
            ImGui::SetNextItemWidth(f * 18);
            if (focusSearch)
            {
                ImGui::SetWindowFocus();
                ImGui::ActivateItemByID(ImGui::GetID("##search"));
                focusSearch = false;
            }
            ImGui::InputTextWithHint("##search", "Search name or id (Ctrl+F)", search, sizeof(search), ImGuiInputTextFlags_EscapeClearsAll);
            ImGui::EndMenuBar();
        }

        // Without a valid supporter token: what the overlay is, how to get it, and how to change settings without it
        void SupporterPanel()
        {
            auto& io = ImGui::GetIO();
            auto display = io.DisplaySize;
            float width = std::min(540.0f * uiScale, display.x - 32);
            ImGui::SetNextWindowPos(ImVec2(display.x / 2, display.y / 2), ImGuiCond_Always, ImVec2(0.5f, 0.5f));
            ImGui::SetNextWindowSizeConstraints(ImVec2(width, 0), ImVec2(width, display.y - 32));
            bool keepOpen = true;
            ImGui::Begin((Title() + "###FusionFixSupporter").c_str(), &keepOpen, ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoSavedSettings);
            if (firstFrame) ImGui::SetWindowFocus();
            ImGui::PushTextWrapPos(0.0f);
            ImGui::TextUnformatted(supporter::text::Heading);
            ImGui::Separator();
            ImGui::TextUnformatted(supporter::text::About);
            ImGui::TextDisabled("%s", supporter::text::StatusLine(supporterStatus));
            ImGui::Spacing();
            ImGui::TextUnformatted(supporter::text::Editing);
            for (size_t i = 0; i < model.plugins.size(); ++i)
            {
                if (model.plugins[i].module != host) continue;
                auto file = model.SettingsFile(i);
                if (!file.empty()) ImGui::TextDisabled("%s%s", supporter::text::SettingsFile, asi_settings::text::Narrow(file.wstring()).c_str());
            }
            ImGui::PopTextWrapPos();
            ImGui::Spacing();
            if (ImGui::Button(supporter::text::PageButton)) ShellExecuteA(nullptr, "open", supporter::text::PageUrl, nullptr, nullptr, SW_SHOWNORMAL);
            ImGui::SameLine();
            if (ImGui::Button(supporter::text::Close)) keepOpen = false;
            if (firstFrame) ImGui::SetItemDefaultFocus();
            if (ImGui::IsKeyPressed(ImGuiKey_Escape) || ImGui::IsKeyPressed(ImGuiKey_GamepadFaceRight)) keepOpen = false;
            ImGui::Separator();
            ImGui::TextDisabled("%s", (KeyName() + " / Back+Start close").c_str());
            ImGui::End();
            firstFrame = false;
            if (!keepOpen) SetOpen(false);
        }

        static float HintWidth(const char* key, const char* text)
        {
            float f = ImGui::GetFontSize();
            return std::max(f * 1.15f, ImGui::CalcTextSize(key).x + f * 0.45f) + ImGui::CalcTextSize(text).x + f * 0.5f;
        }

        static bool FooterHint(const char* key, const char* text, bool button)
        {
            ImGui::PushID(text);
            auto pos = ImGui::GetCursorScreenPos();
            float f = ImGui::GetFontSize();
            float height = ImGui::GetFrameHeight();
            float width = HintWidth(key, text);
            float cap = width - ImGui::CalcTextSize(text).x - f * 0.5f;
            bool pressed = false;
            if (button) pressed = ImGui::InvisibleButton(key, ImVec2(width, height), ImGuiButtonFlags_EnableNav);
            else ImGui::Dummy(ImVec2(width, height));
            auto draw = ImGui::GetWindowDrawList();
            float y = pos.y + (height - f) * 0.5f;
            auto ink = ImGui::GetColorU32(ImGuiCol_Text, button && ImGui::IsItemHovered() ? 1.0f : 0.82f);
            draw->AddRectFilled(ImVec2(pos.x, y - f * 0.08f), ImVec2(pos.x + cap, y + f * 1.08f), ink, 1);
            draw->AddText(ImVec2(pos.x + (cap - ImGui::CalcTextSize(key).x) / 2, y), ImGui::GetColorU32(ImGuiCol_WindowBg), key);
            draw->AddText(ImVec2(pos.x + cap + f * 0.5f, y), ink, text);
            ImGui::PopID();
            return pressed;
        }

        // The menu's background, faded out around the opening
        void Backdrop(ImVec2 display, float f)
        {
            auto draw = ImGui::GetWindowDrawList();
            auto color = ImGui::GetStyleColorVec4(ImGuiCol_WindowBg);
            auto shade = [&](float part)
            {
                auto c = color;
                c.w *= part;
                return ImGui::GetColorU32(c);
            };
            draw->PushClipRectFullScreen(); // the menu bar's strip too
            if (opening.x <= 0) draw->AddRectFilled(ImVec2(0, 0), display, shade(1));
            else
            {
                // Edges with how dark they are; a fade takes several steps so that its corners stay round
                std::vector<ImVec2> columns{ ImVec2(0, 1) }, rows{ ImVec2(0, 1) };
                auto fade = [](std::vector<ImVec2>& edges, float from, float to, bool out)
                {
                    for (int i = 0; i <= 8; ++i)
                    {
                        float part = i / 8.0f;
                        float smooth = part * part * (3 - 2 * part);
                        edges.push_back(ImVec2(from + (to - from) * part, out ? 1 - smooth : smooth));
                    }
                };
                fade(columns, opening.x, opening.x + f * 4, true);
                columns.push_back(ImVec2(display.x, 0));
                fade(rows, opening.y, opening.y + f, true);
                fade(rows, std::max(opening.y + f, opening.z - f * 4), std::max(opening.y + f, opening.z), false);
                rows.push_back(ImVec2(display.y, 1));
                for (size_t y = 0; y + 1 < rows.size(); ++y)
                    for (size_t x = 0; x + 1 < columns.size(); ++x)
                    {
                        auto at = [&](size_t i, size_t j) { return shade(1 - (1 - columns[i].y) * (1 - rows[j].y)); };
                        draw->AddRectFilledMultiColor(ImVec2(columns[x].x, rows[y].x), ImVec2(columns[x + 1].x, rows[y + 1].x),
                            at(x, y), at(x + 1, y), at(x + 1, y + 1), at(x, y + 1));
                    }
            }
            draw->PopClipRect();
        }

        // The whole frame of the game, as large as the column allows
        void Picture(float height)
        {
            auto display = ImGui::GetIO().DisplaySize;
            float width = ImGui::GetContentRegionAvail().x;
            float scale = std::min(width / display.x, height / display.y);
            ImVec2 size(std::floor(display.x * scale), std::floor(display.y * scale));
            auto draw = ImGui::GetWindowDrawList();
            auto start = ImGui::GetCursorScreenPos();
            auto end = ImVec2(start.x + size.x, start.y + size.y);
            if (pictureOpaque) draw->AddCallback(pictureOpaque, this);
            draw->AddImage(ImTextureRef(picture), start, end);
            if (pictureOpaque) draw->AddCallback(ImDrawCallback_ResetRenderState, nullptr);
            draw->AddRect(start, end, ImGui::GetColorU32(ImGuiCol_TextDisabled));
            ImGui::Dummy(size);
            ImGui::Spacing();
        }

        void Draw(bool consumed)
        {
            if (!open) return;
            ClipCursor(nullptr);
            if (supporterStatus != supporter::Status::Valid)
            {
                ImGui::GetBackgroundDrawList()->AddRectFilled(ImVec2(0, 0), ImGui::GetIO().DisplaySize, IM_COL32(0, 3, 7, 160));
                SupporterPanel();
                return;
            }
            auto& io = ImGui::GetIO();
            auto display = io.DisplaySize;
            if (display.x < 1 || display.y < 1) return;
            float f = ImGui::GetFontSize();
            float margin = std::max(display.x * 0.035f, (display.x - 104 * f) / 2);
            const bool oneRow = compact;
            ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, oneRow ? ImVec2(f * 0.5f, f * 0.4f) : ImVec2(margin, f * 0.5f));
            if (oneRow)
            {
                ImGui::SetNextWindowSize(ImVec2(std::min(f * 34, display.x - f), ImGui::GetFrameHeight() + ImGui::GetFrameHeightWithSpacing() + f * 0.8f));
                ImGui::SetNextWindowPos(ImVec2(f * 0.5f, f * 0.5f));
            }
            else
            {
                ImGui::SetNextWindowSize(display);
                ImGui::SetNextWindowPos(ImVec2(0, 0));
            }
            ImGui::Begin("###FusionFixOverlay", nullptr, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove |
                (oneRow ? 0 : ImGuiWindowFlags_MenuBar | ImGuiWindowFlags_NoBackground) | ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoScrollWithMouse);
            ImGui::PopStyleVar();
            if (!oneRow) Backdrop(display, f);
            opening = {};
            auto& g = *ImGui::GetCurrentContext();
            if (io.MouseDelta.x || io.MouseDelta.y || ImGui::IsMouseClicked(0)) usingPad = false;
            for (auto& event : g.InputEventsTrail)
                if (event.Type == ImGuiInputEventType_Key && event.Key.Down)
                    usingPad = ImGui::IsGamepadKey(event.Key.Key);
            bool pad = usingPad;
            bool free = !ImGui::IsAnyItemActive() && !ImGui::IsPopupOpen(nullptr, ImGuiPopupFlags_AnyPopup);
            bool back = !consumed && free && (ImGui::IsKeyPressed(ImGuiKey_Escape, false) || ImGui::IsKeyPressed(ImGuiKey_GamepadFaceRight, false));
            if (back && oneRow)
            {
                compact = false;
                back = false;
            }
            bool close = back && !search[0];
            if (back) search[0] = 0;
            for (auto k : { ImGuiKey_GamepadFaceLeft, ImGuiKey_GamepadL1, ImGuiKey_GamepadR1 })
                ImGui::SetKeyOwner(k, KeyOwner);
            if (!oneRow && io.KeyCtrl && ImGui::IsKeyPressed(ImGuiKey_F)) focusSearch = true;
            status.clear();
            hoverStatus.clear();
            float width = ImGui::GetContentRegionAvail().x;
            if (!oneRow) MenuBar(margin, width, f);
            auto pages = Registry().List(Extension::Kind::Page);
            auto categories = Categories(pages);
            const Tab* tab = nullptr;
            auto old = selected;
            if (!categories.empty())
            {
                int category = 0, page = 0;
                for (int i = 0; i < int(categories.size()); ++i)
                {
                    auto& tabs = categories[i].tabs;
                    for (int j = 0; j < int(tabs.size()); ++j)
                    {
                        if (tabs[j].key == selected || (selectFirstOfPlugin && tabs[j].key.starts_with(selected)))
                        {
                            category = i;
                            page = j;
                            selectFirstOfPlugin = false;
                        }
                    }
                }
                selectFirstOfPlugin = false;
                int step = 0, sub = 0;
                if (free && !oneRow && !io.WantTextInput)
                {
                    step = int(ImGui::IsKeyPressed(ImGuiKey_GamepadR1, ImGuiInputFlags_Repeat, KeyOwner) || ImGui::IsKeyPressed(ImGuiKey_E))
                         - int(ImGui::IsKeyPressed(ImGuiKey_GamepadL1, ImGuiInputFlags_Repeat, KeyOwner) || ImGui::IsKeyPressed(ImGuiKey_Q));
                    sub = int(ImGui::IsKeyPressed(ImGuiKey_GamepadR2) || ImGui::IsKeyPressed(ImGuiKey_GamepadR3) || ImGui::IsKeyPressed(ImGuiKey_PageDown))
                        - int(ImGui::IsKeyPressed(ImGuiKey_GamepadL2) || ImGui::IsKeyPressed(ImGuiKey_GamepadL3) || ImGui::IsKeyPressed(ImGuiKey_PageUp));
                }
                int next = oneRow ? category : Strip(categories, category, step, pad ? "LB" : "Q", pad ? "RB" : "E", true);
                if (category != next) page = 0;
                auto& tabs = categories[next].tabs;
                if (tabs.size() > 1 && !oneRow)
                    page = Strip(tabs, page, sub, pad ? "L3" : "PgUp", pad ? "R3" : "PgDn", false);
                tab = &tabs[page];
                selected = tab->key;
                if (selected != old) search[0] = 0;
            }
            if (search[0]) tab = nullptr;
            if (!oneRow) ImGui::Dummy(ImVec2(0, display.y * 0.025f));
            float height = oneRow ? ImGui::GetFrameHeight() : std::max(f * 3, ImGui::GetContentRegionAvail().y - ImGui::GetFrameHeightWithSpacing() - f);
            bool wide = tab && tab->extension && tab->extension->fullWidth;
            // Full-width pages lay themselves out and have no rows to single out
            bool canCompact = tab && !wide;
            if (oneRow && !canCompact) compact = false;
            else if (canCompact && free && !io.WantTextInput && !io.KeyCtrl && (ImGui::IsKeyPressed(ImGuiKey_H, false) || ImGui::IsKeyPressed(ImGuiKey_GamepadBack, false)))
            {
                compact = !compact;
                OverlayUI::leaveHeader = compact;
            }
            ImGui::PushID(search[0] ? "results" : selected.c_str());
            // The one visible line of the compact view is the focused row
            if (oneRow && pageWindow && g.NavWindow == pageWindow)
                ImGui::SetNextWindowScroll(ImVec2(0, pageWindow->NavRectRel[0].Min.y + pageWindow->DC.CursorStartPos.y + pageWindow->Scroll.y - pageWindow->Pos.y));
            ImGui::BeginChild("page", ImVec2(wide || oneRow ? width : width * 0.57f, height), ImGuiChildFlags_NavFlattened, oneRow ? ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse : 0);
            pageWindow = ImGui::GetCurrentWindow();
            if ((firstFrame || focusPage || old != selected) && !search[0])
            {
                focusPage = false;
                ImGui::SetScrollY(0);
                ImGui::SetWindowFocus();
                ImGui::SetNavCursorVisible(true);
                ImGui::SetKeyboardFocusHere();
            }
            if (search[0]) Results();
            else if (!tab) ImGui::TextDisabled("No plugin with settings was found.");
            else if (tab->extension) RunExtension(*tab->extension);
            else
            {
                PresetRow(tab->plugin);
                Page(tab->plugin, *tab->page);
            }
            if (!model.message.empty()) ImGui::TextWrapped("%s", model.message.c_str());
            ImGui::EndChild();
            if (!wide && !oneRow)
            {
                ImGui::SameLine(0, width * 0.035f);
                ImGui::BeginChild("details", ImVec2(width * 0.395f, height), ImGuiChildFlags_NavFlattened);
                auto& line = hoverStatus.empty() ? status : hoverStatus;
                // A page with details of its own needs the whole column for them
                if (!(tab && tab->extension && tab->extension->details))
                {
                    if (framed && picture != ImTextureID_Invalid) Picture(height * 0.7f);
                    else
                    {
                        auto top = ImGui::GetCursorScreenPos();
                        float text = std::max(3 * ImGui::GetTextLineHeight(), ImGui::CalcTextSize(line.c_str(), nullptr, false, ImGui::GetContentRegionAvail().x).y);
                        float lower = height - text - ImGui::GetTextLineHeightWithSpacing() - f;
                        if (lower > height * 0.3f)
                        {
                            ImGui::SetCursorPosY(ImGui::GetCursorPosY() + lower);
                            opening = ImVec4(top.x - width * 0.035f, top.y - display.y * 0.025f, top.y + lower - f * 0.5f, 0);
                        }
                    }
                }
                if (tab) ImGui::TextDisabled("%s", tab->title.c_str());
                ImGui::Separator();
                ImGui::Spacing();
                ImGui::PushTextWrapPos();
                ImGui::TextUnformatted(line.c_str());
                ImGui::PopTextWrapPos();
                if (tab && tab->extension && tab->extension->details) RunExtension(*tab->extension, true);
                ImGui::EndChild();
            }
            ImGui::PopID();
            collapseAll = expandAll = false;
            if (oneRow)
            {
                OverlayUI::leaveHeader = false;
                if (FooterHint(pad ? "Back" : "H", "Show the whole menu", true)) compact = false;
                Confirmation();
                ImGui::End();
                firstFrame = false;
                return;
            }
            ImGui::Separator();
            const char* resetKey = pad ? "X" : "Del";
            const char* confirmKey = pad ? "A" : "Enter";
            const char* backKey = pad ? "B" : "Esc";
            float footer = HintWidth("F6", "Reset all") + HintWidth("F7", "Reset page") + HintWidth(resetKey, "Reset")
                + HintWidth(confirmKey, "Confirm") + HintWidth(backKey, "Back") + 4 * f;
            if (pad) footer += HintWidth("Y", "Menu") + f;
            if (canCompact) footer += HintWidth(pad ? "Back" : "H", "Only this row") + f;
            ImGui::SetCursorPosX(margin + std::max(0.0f, (width - footer) / 2));
            bool all = FooterHint("F6", "Reset all", true) || (free && ImGui::IsKeyPressed(ImGuiKey_F6, false));
            ImGui::SameLine(0, f);
            ImGui::BeginDisabled(!tab || !tab->page);
            bool reset = FooterHint("F7", "Reset page", true) || (free && ImGui::IsKeyPressed(ImGuiKey_F7, false));
            ImGui::EndDisabled();
            if (all || (reset && tab && tab->page))
            {
                pending = all ? model.ResetChanges() : model.ResetChanges(tab->plugin, tab->page);
                presetName = all ? "Reset all settings" : "Reset " + tab->title;
                openConfirmation = true;
            }
            ImGui::SameLine(0, f);
            FooterHint(resetKey, "Reset", false);
            if (pad)
            {
                ImGui::SameLine(0, f);
                FooterHint("Y", "Menu", false);
            }
            ImGui::SameLine(0, f);
            FooterHint(confirmKey, "Confirm", false);
            if (canCompact)
            {
                ImGui::SameLine(0, f);
                FooterHint(pad ? "Back" : "H", "Only this row", false);
            }
            ImGui::SameLine(0, f);
            if (FooterHint(backKey, "Back", true))
            {
                if (search[0]) search[0] = 0;
                else close = true;
            }
            Confirmation();
            ImGui::End();
            firstFrame = false;
            if (close) SetOpen(false);
        }
    };
}
#endif
