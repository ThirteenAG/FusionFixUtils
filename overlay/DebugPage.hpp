#pragma once
// The debug menu's common page in the overlay: free camera, time of day, weather, teleport and game speed, each shown
// only when the fix provided it (Debug.hpp). Include after the overlay's renderer header (OverlayD3D9.hpp, ...) and
// call asi_debug::AddMenuPage(&overlay) once at init (Ctrl+M then opens the overlay on it). Without ASI_OVERLAY it does nothing.
#include <cstdio>
#include "Overlay.hpp"
#include "Debug.hpp"

namespace asi_debug
{
#ifdef ASI_OVERLAY
    inline std::string FormatVector(const Vector& v)
    {
        char text[96];
        snprintf(text, sizeof(text), "%.2f, %.2f, %.2f", v.x, v.y, v.z);
        return text;
    }

    inline void DrawMenu(asi_overlay::OverlayUI& ui)
    {
        if (ui.Section("Free camera"))
        {
            bool on = FreeCamera::Active();
            if (ui.Toggle("Free camera", on, "Ctrl+B. Fly with W/A/S/D, Q/E or C/Space down and up, the mouse or the arrow keys to look; Shift faster, Alt slower. Pad: left stick moves, right stick looks, triggers down and up, RB or L3 faster, LB slower."))
                FreeCamera::Set(on);
            ui.Slider("Speed", FreeCamera::speed, FreeCamera::maxSpeed / 2000.0f, FreeCamera::maxSpeed, "%.1f units/s", "How fast the camera flies, in the game's units per second.");
            ui.Slider("Mouse sensitivity", FreeCamera::sensitivity, 0.01f, 0.5f, "%.2f deg", "Degrees per mouse count.");
            ui.Slider("Field of view", FreeCamera::fov, 0.0f, 120.0f, FreeCamera::fov > 0.0f ? "%.0f deg" : "Game's", "0 keeps the game's field of view.");
            ui.Toggle("Invert look", FreeCamera::invertY);
            bool pass = FreeCamera::PassesInput();
            if (ui.Toggle("Game keeps input", pass, "The game still sees keys, mouse and pad while the camera flies."))
                FreeCamera::PassInput(pass);
            ui.Value("Camera", FormatVector(FreeCamera::Position()));
        }

        auto time = Menu::Time();
        if (time.get && time.set && ui.Section("Time"))
        {
            float hours = time.get();
            if (ui.Slider("Time of day", hours, 0.0f, 24.0f, "%.2f h"))
                time.set(hours);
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
            if (ui.Combo("Weather", index, weather.names))
                weather.set(index);
        }

        auto teleport = Menu::TeleportProvider();
        if (teleport.get && teleport.set && ui.Section("Teleport"))
        {
            Vector player;
            bool havePlayer = teleport.get(player);
            ui.Value("Player", havePlayer ? FormatVector(player) : "No player");
            if (havePlayer)
            {
                if (ui.Button("Player to camera", "Moves the player to where the camera is.", "Move"))
                    teleport.set(FreeCamera::Position());
                if (ui.Button("Save this spot", "Keeps the player's position in the list below for this session.", "Save"))
                    Menu::Spots().push_back(player);
                auto& spots = Menu::Spots();
                for (size_t i = 0; i < spots.size(); ++i)
                {
                    std::string label = "Go to " + FormatVector(spots[i]) + "##" + std::to_string(i);
                    if (ui.Button(label.c_str(), "Moves the player there.", "Go"))
                        teleport.set(spots[i]);
                }
            }
        }

        auto speed = Menu::Speed();
        if (speed.get && speed.set && ui.Section("Game speed"))
        {
            float value = speed.get();
            if (ui.Slider("Game speed", value, 0.0f, 4.0f, "%.2f x", "0 stops the world, 1 is normal."))
                speed.set(value);
            if (ui.Button("Normal speed", nullptr, "Reset"))
                speed.set(1.0f);
        }
    }

    // With the host's overlay, Ctrl+M opens it on this page
    inline int AddMenuPage(asi_overlay::Overlay* overlay = nullptr)
    {
        int id = asi_overlay::Overlay::AddPage("Debug", "Debug menu", DrawMenu, -100);
        if (overlay)
        {
            overlay->pageHotkey = 'M';
            overlay->pageHotkeyTarget = id;
        }
        return id;
    }
#else
    template<typename T = void> inline int AddMenuPage(T* = nullptr) { return 0; }
#endif
}
