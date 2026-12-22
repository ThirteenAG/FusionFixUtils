#pragma once
// Debug tools of the in-game overlay: a free camera (Ctrl+B) and the debug menu's common items (time of day, weather,
// teleport, game speed). Debug builds only (ASI_OVERLAY); without it everything here is an empty inline function and
// Active() is constant false, so fixes need no #ifdef around the calls.
//
// A fix connects the game:
//   - Camera: from the game's camera update (once per frame, on the thread that builds the view), call
//     asi_debug::FreeCamera::Update(dt, position, forward, up). While the camera flies it returns true and has written
//     its own position and orientation into the arguments; the fix builds the game's view from them. While it is off it
//     only remembers the game's camera, so switching on starts where the game's camera is.
//   - Input: the game should not see keys, mouse and pad while the camera flies. BlocksGameInput() tells the fix's
//     input hooks. Mouse movement comes from AddMouse(dx, dy) when the fix has a mouse hook (raw counts); without one
//     the camera reads the cursor and keeps it in the middle of the window.
//   - Menu items: SetTime/SetWeather/SetTeleport/SetSpeed give the debug menu what the game can do. The menu shows only
//     what a fix provided. Game-specific items go on pages of their own (Overlay::AddPage("Debug", ...)).
//
// World space: `up` is the world's up axis as the game has it (0,0,1 or 0,1,0). `rightHanded` says how the game's axes
// turn: it decides which way "right" is for strafing and turning. The camera keeps a forward vector and turns it about
// the world's up axis and its own right axis, so no Euler convention of the game is needed.
#include <windows.h>
#include <cmath>
#include <functional>
#include <string>
#include <vector>

#ifdef ASI_OVERLAY
#include <Xinput.h>
#include <algorithm>
#include <atomic>
#include <mutex>
#include "Extensions.hpp"
#endif

namespace asi_debug
{
    struct Vector
    {
        float x = 0, y = 0, z = 0;

        Vector operator+(const Vector& o) const { return { x + o.x, y + o.y, z + o.z }; }
        Vector operator-(const Vector& o) const { return { x - o.x, y - o.y, z - o.z }; }
        Vector operator*(float s) const { return { x * s, y * s, z * s }; }
        float Dot(const Vector& o) const { return x * o.x + y * o.y + z * o.z; }
        Vector Cross(const Vector& o) const { return { y * o.z - z * o.y, z * o.x - x * o.z, x * o.y - y * o.x }; }
        float Length() const { return std::sqrt(Dot(*this)); }
        Vector Normalized() const { float l = Length(); return l > 1e-6f ? *this * (1.0f / l) : *this; }
    };

    // What the debug menu can do in a game. Each is optional; a missing one hides its rows.
    struct TimeOfDay
    {
        std::function<float()> get;             // hours, 0..24
        std::function<void(float)> set;
        std::function<bool()> frozen;           // optional: the clock stands still
        std::function<void(bool)> freeze;
    };

    struct Weather
    {
        std::vector<std::string> names;         // the game's weather types, in the game's order
        std::function<int()> get;               // index into names, -1 when unknown
        std::function<void(int)> set;
    };

    struct Teleport
    {
        std::function<bool(Vector&)> get;       // the player's position; false when there is no player right now
        std::function<void(const Vector&)> set; // moves the player (and its vehicle, if the game needs that)
    };

    struct GameSpeed
    {
        std::function<float()> get;             // 1 = normal
        std::function<void(float)> set;
        float minimum = 0.0f;                   // the slowest rate the game can run at
    };

#ifdef ASI_OVERLAY
    namespace detail
    {
        inline Vector Rotate(const Vector& v, const Vector& axis, float angle)
        {
            // Rodrigues' rotation about a unit axis
            float c = std::cos(angle), s = std::sin(angle);
            return v * c + axis.Cross(v) * s + axis * (axis.Dot(v) * (1.0f - c));
        }

        inline decltype(&XInputGetState) XInputState()
        {
            static auto getState = []
            {
                for (auto name : { L"xinput1_4.dll", L"xinput9_1_0.dll", L"xinput1_3.dll" })
                {
                    if (auto dll = LoadLibraryW(name))
                    {
                        if (auto f = GetProcAddress(dll, "XInputGetState"))
                            return reinterpret_cast<decltype(&XInputGetState)>(f);
                    }
                }
                return decltype(&XInputGetState)(nullptr);
            }();
            return getState;
        }

        // Keys held, from the game window's messages (FreeCamera::Message) and from the keyboard's state
        inline std::atomic<bool> held[256]{};
        inline bool Down(int key) { return held[key & 0xFF].load() || (GetAsyncKeyState(key) & 0x8000) != 0; }

        inline bool OwnWindowFocused(HWND window)
        {
            auto foreground = GetForegroundWindow();
            if (!foreground)
                return false;
            DWORD process = 0;
            GetWindowThreadProcessId(foreground, &process);
            return window ? foreground == window : process == GetCurrentProcessId();
        }

        inline float Stick(SHORT value, SHORT deadZone)
        {
            if (value > deadZone)
                return float(value - deadZone) / float(32767 - deadZone);
            if (value < -deadZone)
                return float(value + deadZone) / float(32768 - deadZone);
            return 0.0f;
        }
    }

    class FreeCamera
    {
    public:
        // Settings the menu changes
        static inline float speed = 10.0f;          // world units per second (the fix sets a sensible default for its scale)
        static inline float maxSpeed = 200.0f;      // the menu's speed slider goes up to this
        static inline float sensitivity = 0.12f;    // degrees per mouse count
        static inline float padTurnRate = 120.0f;   // degrees per second at full stick
        static inline float fov = 0.0f;             // degrees; 0 keeps the game's
        static inline bool rightHanded = true;
        static inline bool overhead = false;        // forward points along the map, up changes height
        static inline bool invertY = false;
        static inline int hotkey = 'B';             // with Ctrl
        static inline HWND window = nullptr;        // the game's window, for focus and the cursor fallback
        static inline bool available = true;        // false: the game has no camera to replace, the menu leaves it out

        static bool Active() { return active.load(); }

        // From the game window's procedure, before the game sees the message: keys and raw mouse input for the
        // camera. Returns true when the message is the camera's and the game shouldn't see it.
        static bool Message(UINT message, WPARAM wParam, LPARAM lParam)
        {
            switch (message)
            {
            case WM_KEYDOWN:
            case WM_SYSKEYDOWN:
            case WM_KEYUP:
            case WM_SYSKEYUP:
            {
                const bool down = message == WM_KEYDOWN || message == WM_SYSKEYDOWN;
                int key = int(wParam & 0xFF);
                if (key == VK_LCONTROL || key == VK_RCONTROL) key = VK_CONTROL;
                if (key == VK_LSHIFT || key == VK_RSHIFT) key = VK_SHIFT;
                if (key == VK_LMENU || key == VK_RMENU) key = VK_MENU;
                detail::held[key] = down;
                if (down && key == hotkey && detail::Down(VK_CONTROL) && !(lParam & (1LL << 30)) && !Instance().asyncHeld.load())
                {
                    // Off right away, even when no camera update comes; on needs the game's view first
                    // A second press before the update cancels a pending on; the key counts as held until released
                    if (active.load())
                        active = false;
                    else
                        Instance().toggleRequested = !Instance().toggleRequested.load();
                    Instance().messageHeld = true;
                    return true;
                }
                return BlocksGameInput();
            }
            case WM_KILLFOCUS:
                for (auto& key : detail::held)
                    key = false;
                return false;
            case WM_INPUT:
            {
                if (!active.load())
                    return false;
                RAWINPUT input{};
                UINT size = sizeof(input);
                if (GetRawInputData(reinterpret_cast<HRAWINPUT>(lParam), RID_INPUT, &input, &size, sizeof(RAWINPUTHEADER)) != UINT(-1) &&
                    input.header.dwType == RIM_TYPEMOUSE && !(input.data.mouse.usFlags & MOUSE_MOVE_ABSOLUTE))
                    AddMouse(input.data.mouse.lLastX, input.data.mouse.lLastY);
                return false;
            }
            case WM_MOUSEMOVE:
            case WM_LBUTTONDOWN:
            case WM_LBUTTONUP:
            case WM_RBUTTONDOWN:
            case WM_RBUTTONUP:
            case WM_MOUSEWHEEL:
                return BlocksGameInput();
            default:
                return false;
            }
        }
        // The game passes its field of view, so the menu can change it
        static bool HasFov() { return hasFov.load(); }
        static float GameFov() { return gameFov.load(); }
        static bool BlocksGameInput() { return active.load() && !Instance().passInput; }

        static void Toggle() { Set(!active.load()); }
        static void Set(bool on)
        {
            std::lock_guard lock(Instance().mutex);
            auto& s = Instance();
            if (on && !s.haveGame)
                return;     // nothing to start from yet
            if (on && !active.load())
            {
                s.position = s.gamePosition;
                s.forward = s.gameForward;
                s.mouseX = s.mouseY = 0;
                s.cursorCentred = false;
            }
            active = on;
        }

        // The fix feeds the mouse itself (AddMouse); the camera never moves the cursor to read it
        static void UseOwnMouse()
        {
            auto& s = Instance();
            std::lock_guard lock(s.mutex);
            s.mouseFed = true;
        }

        // Raw mouse counts from the fix's mouse hook, any thread
        static void AddMouse(int dx, int dy)
        {
            auto& s = Instance();
            std::lock_guard lock(s.mutex);
            s.mouseX += dx;
            s.mouseY += dy;
            s.mouseFed = true;
        }

        // Once per frame from the game's camera. In: the game's camera. Out (returns true): the free camera's.
        static bool Update(float dt, Vector& position, Vector& forward, Vector& up, float* fovDegrees = nullptr)
        {
            auto& s = Instance();
            std::lock_guard lock(s.mutex);
            dt = std::clamp(dt, 0.0f, 0.25f);
            hasFov = fovDegrees != nullptr;
            if (fovDegrees && fov <= 0.0f)
                gameFov = *fovDegrees;
            s.worldUp = up.Normalized();
            if (!active.load())
            {
                s.gamePosition = position;
                s.gameForward = forward.Normalized();
                s.haveGame = true;
                s.Hotkey();
                return false;
            }
            s.Hotkey();
            if (!active.load())
                return false;
            s.Fly(dt);
            position = s.position;
            forward = s.forward;
            auto right = s.Right();
            up = right.Cross(s.forward) * (rightHanded ? 1.0f : -1.0f);
            if (fovDegrees && fov > 0.0f)
                *fovDegrees = fov;
            return true;
        }

        // The game's camera as last seen while the free camera was off (for "teleport player to camera" and the menu)
        static Vector Position() { std::lock_guard lock(Instance().mutex); return active.load() ? Instance().position : Instance().gamePosition; }
        // Only while the free camera is on: the game's own camera is the game's
        static void SetPosition(const Vector& to) { std::lock_guard lock(Instance().mutex); if (active.load()) Instance().position = to; }
        static Vector Forward() { std::lock_guard lock(Instance().mutex); return active.load() ? Instance().forward : Instance().gameForward; }

        // Let the game see input while flying (to drive a car with the camera elsewhere, for one)
        static void PassInput(bool pass) { Instance().passInput = pass; }
        static bool PassesInput() { return Instance().passInput; }

    private:
        static inline std::atomic<bool> active = false;
        static inline std::atomic<bool> hasFov = false;
        static inline std::atomic<float> gameFov = 0.0f;

        std::mutex mutex;
        Vector gamePosition, gameForward{ 0, 1, 0 };
        Vector position, forward{ 0, 1, 0 }, worldUp{ 0, 0, 1 };
        bool haveGame = false;
        int mouseX = 0, mouseY = 0;
        bool mouseFed = false;
        bool cursorCentred = false;
        bool hotkeyHeld = false;
        bool passInput = false;
        std::atomic<bool> toggleRequested = false;
        std::atomic<bool> messageHeld = false;
        std::atomic<bool> asyncHeld = false;     // the camera update saw this press on the keyboard already

        static FreeCamera& Instance() { static FreeCamera s; return s; }

        Vector Right() const
        {
            auto right = forward.Cross(worldUp).Normalized();
            return rightHanded ? right : right * -1.0f;
        }

        void Hotkey()
        {
            // The physical keyboard when the window's messages don't reach the camera; a toggle from a message wins
            bool down = detail::OwnWindowFocused(window) && (GetAsyncKeyState(VK_CONTROL) & 0x8000) && (GetAsyncKeyState(hotkey) & 0x8000);
            bool requested = toggleRequested.exchange(false);
            if (messageHeld.exchange(false))
                hotkeyHeld = true;
            if (requested || (down && !hotkeyHeld))
            {
                bool on = !active.load();
                if (!on || haveGame)
                {
                    if (on)
                    {
                        position = gamePosition;
                        forward = gameForward;
                        mouseX = mouseY = 0;
                        cursorCentred = false;
                    }
                    active = on;
                }
            }
            hotkeyHeld = down || requested;
            asyncHeld = down;
        }

        void Fly(float dt)
        {
            float yaw = 0.0f, pitch = 0.0f;             // degrees, right and up positive
            Vector move;                                // camera space: x right, y forward, z up
            float boost = 1.0f;

            // Keys count while the game's window has the keyboard, or when its messages said they are held
            bool focused = detail::OwnWindowFocused(window);
            if (focused && !mouseFed && !overhead)
                CursorMouse();
            yaw += float(mouseX) * sensitivity;
            pitch -= float(mouseY) * sensitivity;
            mouseX = mouseY = 0;
            if (focused || std::any_of(std::begin(detail::held), std::end(detail::held), [](auto& k) { return k.load(); }))
            {
                if (!detail::Down(VK_CONTROL))
                {
                    move.y += float(detail::Down('W')) - float(detail::Down('S'));
                    move.x += float(detail::Down('D')) - float(detail::Down('A'));
                    move.z += float(detail::Down('E') || detail::Down(VK_SPACE)) - float(detail::Down('Q') || detail::Down('C'));
                    if (detail::Down(VK_SHIFT)) boost *= 4.0f;
                    if (detail::Down(VK_MENU)) boost *= 0.25f;
                    float keyTurn = padTurnRate * dt;
                    yaw += keyTurn * (float(detail::Down(VK_RIGHT)) - float(detail::Down(VK_LEFT)));
                    pitch += keyTurn * (float(detail::Down(VK_UP)) - float(detail::Down(VK_DOWN)));
                }
            }

            if (auto getState = detail::XInputState())
            {
                XINPUT_STATE pad{};
                for (DWORD i = 0; i < XUSER_MAX_COUNT; ++i)
                {
                    if (getState(i, &pad) != ERROR_SUCCESS)
                        continue;
                    auto& g = pad.Gamepad;
                    move.x += detail::Stick(g.sThumbLX, XINPUT_GAMEPAD_LEFT_THUMB_DEADZONE);
                    move.y += detail::Stick(g.sThumbLY, XINPUT_GAMEPAD_LEFT_THUMB_DEADZONE);
                    move.z += float(g.bRightTrigger) / 255.0f - float(g.bLeftTrigger) / 255.0f;
                    yaw += detail::Stick(g.sThumbRX, XINPUT_GAMEPAD_RIGHT_THUMB_DEADZONE) * padTurnRate * dt;
                    pitch += detail::Stick(g.sThumbRY, XINPUT_GAMEPAD_RIGHT_THUMB_DEADZONE) * padTurnRate * dt;
                    if (g.wButtons & XINPUT_GAMEPAD_LEFT_THUMB) boost *= 4.0f;
                    if (g.wButtons & XINPUT_GAMEPAD_RIGHT_SHOULDER) boost *= 4.0f;
                    if (g.wButtons & XINPUT_GAMEPAD_LEFT_SHOULDER) boost *= 0.25f;
                    break;
                }
            }

            if (overhead)
            {
                float step = speed * boost * dt;
                position = position + Right() * (move.x * step) + forward * (move.y * step) + worldUp * (move.z * step);
                return;
            }
            if (invertY)
                pitch = -pitch;

            constexpr float Radians = 3.14159265f / 180.0f;
            // Turning right is clockwise seen from above: negative about up in a right-handed world
            float turn = (rightHanded ? -yaw : yaw) * Radians;
            forward = detail::Rotate(forward, worldUp, turn).Normalized();
            auto right = Right();
            float tilt = (rightHanded ? pitch : -pitch) * Radians;
            auto turned = detail::Rotate(forward, right, tilt).Normalized();
            // Stop just short of straight up or down, where right would be undefined
            if (std::fabs(turned.Dot(worldUp)) < 0.995f)
                forward = turned;

            right = Right();
            float step = speed * boost * dt;
            position = position + right * (move.x * step) + forward * (move.y * step) + worldUp * (move.z * step);
        }

        // Without the fix's raw mouse: the cursor's movement from the middle of the window, then back to the middle
        void CursorMouse()
        {
            HWND target = window ? window : GetForegroundWindow();
            RECT rect{};
            if (!target || !GetClientRect(target, &rect))
                return;
            POINT centre{ (rect.right - rect.left) / 2, (rect.bottom - rect.top) / 2 };
            ClientToScreen(target, &centre);
            POINT cursor{};
            GetCursorPos(&cursor);
            if (cursorCentred)
            {
                mouseX += cursor.x - centre.x;
                mouseY += cursor.y - centre.y;
            }
            SetCursorPos(centre.x, centre.y);
            cursorCentred = true;
        }
    };

    class Menu
    {
    public:
        static void SetTime(TimeOfDay time) { std::lock_guard lock(Instance().mutex); Instance().time = std::move(time); }
        static void SetWeather(Weather weather) { std::lock_guard lock(Instance().mutex); Instance().weather = std::move(weather); }
        static void SetTeleport(Teleport teleport) { std::lock_guard lock(Instance().mutex); Instance().teleport = std::move(teleport); }
        static void SetSpeed(GameSpeed speed) { std::lock_guard lock(Instance().mutex); Instance().speed = std::move(speed); }

        static TimeOfDay Time() { std::lock_guard lock(Instance().mutex); return Instance().time; }
        static asi_debug::Weather WeatherProvider() { std::lock_guard lock(Instance().mutex); return Instance().weather; }
        static asi_debug::Teleport TeleportProvider() { std::lock_guard lock(Instance().mutex); return Instance().teleport; }
        static GameSpeed Speed() { std::lock_guard lock(Instance().mutex); return Instance().speed; }

        // Saved spots for teleporting, kept for the session
        static std::vector<Vector>& Spots() { return Instance().spots; }

    private:
        std::mutex mutex;
        TimeOfDay time;
        asi_debug::Weather weather;
        asi_debug::Teleport teleport;
        GameSpeed speed;
        std::vector<Vector> spots;

        static Menu& Instance() { static Menu s; return s; }
    };
#else
    class FreeCamera
    {
    public:
        static inline float speed = 10.0f, maxSpeed = 200.0f, sensitivity = 0.12f, padTurnRate = 120.0f, fov = 0.0f;
        static inline bool rightHanded = true, invertY = false, overhead = false;
        static inline int hotkey = 'B';
        static inline HWND window = nullptr;
        static inline bool available = true;
        static constexpr bool Active() { return false; }
        static constexpr bool HasFov() { return false; }
        static constexpr float GameFov() { return 0.0f; }
        static constexpr bool BlocksGameInput() { return false; }
        static void Toggle() {}
        static void Set(bool) {}
        static void AddMouse(int, int) {}
        static void UseOwnMouse() {}
        static bool Message(UINT, WPARAM, LPARAM) { return false; }
        static bool Update(float, Vector&, Vector&, Vector&, float* = nullptr) { return false; }
        static Vector Position() { return {}; }
        static void SetPosition(const Vector&) {}
        static Vector Forward() { return {}; }
        static void PassInput(bool) {}
        static constexpr bool PassesInput() { return false; }
    };

    class Menu
    {
    public:
        static void SetTime(const TimeOfDay&) {}
        static void SetWeather(const Weather&) {}
        static void SetTeleport(const Teleport&) {}
        static void SetSpeed(const GameSpeed&) {}
    };
#endif
}
