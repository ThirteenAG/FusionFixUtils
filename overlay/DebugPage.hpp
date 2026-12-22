#pragma once
// The debug menu's common page in the overlay: free camera, time of day, weather, teleport and game speed, each shown
// only when the fix provided it (Debug.hpp). Include after the overlay's renderer header (OverlayD3D9.hpp, ...) and
// call asi_debug::AddMenuPage() once at init; it is a page of the overlay (Ctrl+F10). Without ASI_OVERLAY it does nothing.
#include <cstdio>
#include "Overlay.hpp"
#include "Debug.hpp"

namespace asi_debug
{
#ifdef ASI_OVERLAY
    inline std::string FormatVector(const Vector& v)
    {
        char text[96];
        snprintf(text, sizeof(text), "X %.1f   Y %.1f   Z %.1f", v.x, v.y, v.z);
        return text;
    }

    // What goes to the clipboard, and back through OverlayUI::Coordinates
    inline std::string CopyVector(const Vector& v)
    {
        char text[96];
        snprintf(text, sizeof(text), "%.2f, %.2f, %.2f", v.x, v.y, v.z);
        return text;
    }

    // 23.95 -> 23:57
    inline std::string FormatTime(float hours)
    {
        const int minutes = int(hours * 60.0f + 0.01f) % (24 * 60);
        char text[8];
        snprintf(text, sizeof(text), "%02d:%02d", minutes / 60, minutes % 60);
        return text;
    }

    inline void DrawMenu(asi_overlay::OverlayUI& ui)
    {
        if (FreeCamera::available && ui.Section("Free camera"))
        {
            bool on = FreeCamera::Active();
            if (ui.Toggle("Free camera", on, "Ctrl+B. Fly with W/A/S/D, Q/E or C/Space down and up, the mouse or the arrow keys to look; Shift faster, Alt slower. Pad: left stick moves, right stick looks, triggers down and up, RB or L3 faster, LB slower."))
                FreeCamera::Set(on);
            // Both are shown against the default: the game's own units mean nothing to the reader
            static const float normalSpeed = FreeCamera::speed, normalSensitivity = FreeCamera::sensitivity;
            float factor = FreeCamera::speed / normalSpeed;
            char shown[32];
            snprintf(shown, sizeof(shown), factor < 1.0f ? "%.2fx" : "%.1fx", factor);
            if (ui.Slider("Speed", factor, 0.05f, FreeCamera::maxSpeed / normalSpeed, factor <= 1.0f ? 0.05f : 0.5f, std::abs(factor - 1.0f) < 0.01f ? "Normal" : shown, "How fast the camera flies."))
                FreeCamera::speed = factor * normalSpeed;
            float sensitivity = FreeCamera::sensitivity / normalSensitivity;
            if (ui.Percent("Mouse sensitivity", sensitivity, 0.1f, 4.0f))
                FreeCamera::sensitivity = sensitivity * normalSensitivity;
            if (FreeCamera::HasFov())
            {
                constexpr float same = 9.0f; // the slider's left end
                const bool own = FreeCamera::fov > 0.0f;
                float fov = own ? FreeCamera::fov : same;
                if (ui.Slider("Field of view", fov, same, 120.0f, 1.0f,
                    own ? std::to_string(std::lround(fov)) + " degrees" : "Same as the game", "All the way left keeps the game's field of view."))
                {
                    // The first step starts at the game's angle, not at the slider's end
                    if (!own && fov == same + 1.0f && FreeCamera::GameFov() > fov)
                        fov = std::min(std::round(FreeCamera::GameFov()), 120.0f);
                    FreeCamera::fov = fov > same ? fov : 0.0f;
                }
            }
            ui.Toggle("Invert look", FreeCamera::invertY);
            bool pass = FreeCamera::PassesInput();
            if (ui.Toggle("Game keeps input", pass, "The game still sees keys, mouse and pad while the camera flies."))
                FreeCamera::PassInput(pass);
            auto camera = FreeCamera::Position();
            if (!FreeCamera::Active())
                ui.Value("Camera position", FormatVector(camera), nullptr, CopyVector(camera));
            else if (ui.Coordinates("Camera position", camera.x, camera.y, camera.z, "Moves the free camera."))
                FreeCamera::SetPosition(camera);
        }

        auto time = Menu::Time();
        if (time.get && time.set && ui.Section("Time"))
        {
            float hours = time.get();
            if (ui.Slider("Time of day", hours, 0.0f, 23.0f + 59.0f / 60.0f, 1.0f / 60.0f, FormatTime(hours)))
                time.set(hours + 0.1f / 3600.0f); // just past the minute, for games that round down
            if (time.frozen && time.freeze)
            {
                bool frozen = time.frozen();
                if (ui.Toggle("Stop the clock", frozen))
                    time.freeze(frozen);
            }
        }

        auto weather = Menu::WeatherProvider();
        if (weather.get && weather.set && !weather.names.empty() && ui.Section("Weather"))
        {
            int index = weather.get();
            if (ui.Combo("Weather", index, weather.names, nullptr, "Other"))
                weather.set(index);
        }

        auto teleport = Menu::TeleportProvider();
        if (teleport.get && teleport.set && ui.Section("Teleport"))
        {
            Vector player;
            bool havePlayer = teleport.get(player);
            if (!havePlayer)
                ui.Value("Player position", "No player");
            else
            {
                auto target = player;
                if (ui.Coordinates("Player position", target.x, target.y, target.z, "Moves the player."))
                    teleport.set(target);
                if (FreeCamera::available && ui.Button("Player to camera", "Moves the player to where the camera is.", "Move"))
                    teleport.set(FreeCamera::Position());
                if (ui.Button("Save this spot", "Keeps the player's position in the list below for this session.", "Save"))
                    Menu::Spots().push_back(player);
                auto& spots = Menu::Spots();
                for (size_t i = 0; i < spots.size(); ++i)
                {
                    std::string label = "Spot " + std::to_string(i + 1), hint = "Moves the player to " + FormatVector(spots[i]) + ".";
                    if (ui.Button(label.c_str(), hint.c_str(), "Go"))
                        teleport.set(spots[i]);
                    auto name = label + " position";
                    ui.Coordinates(name.c_str(), spots[i].x, spots[i].y, spots[i].z, "Changes the saved spot.");
                }
            }
        }

        auto speed = Menu::Speed();
        if (speed.get && speed.set && ui.Section("Game speed"))
        {
            float value = speed.get();
            if (ui.Percent("Game speed", value, speed.minimum, 4.0f, "100% is normal."))
                speed.set(value);
            if (ui.Button("Normal speed", nullptr, "Reset"))
                speed.set(1.0f);
        }
    }

    inline int AddMenuPage()
    {
        return asi_overlay::Overlay::AddPage("Debug", "Debug menu", DrawMenu, -100);
    }
#else
    inline int AddMenuPage() { return 0; }
#endif
}
