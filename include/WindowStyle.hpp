#pragma once

// Window style helpers for windowed and borderless game modes.
//
// - SquareCorners(window): no rounded corners on Windows 11 (a no-op before); call again after the game restyles.
// - Follow(window, exclusive): follow a game-managed window on its owning thread, including mode changes.
// - FollowClass(name): the same for the window of a class, from its creation.
// - Place(window, clientWidth, clientHeight): centers the window on its monitor; at desktop size the client area covers
//   the monitor exactly with the frame outside the screen (looks like borderless fullscreen). Unplace undoes it.
// - WindowRect(monitor, clientWidth, clientHeight, frame): the placement computation alone.

#include <windows.h>
#include <commctrl.h>
#include <shobjidl.h>
#include <algorithm>

namespace WindowStyle
{
    // The frame around a client area: AdjustWindowRectEx of an empty rect (left/top negative, right/bottom positive)
    struct Frame
    {
        LONG left = 0, top = 0, right = 0, bottom = 0;
        LONG Width() const { return right - left; }
        LONG Height() const { return bottom - top; }
    };

    namespace detail
    {
        inline HMODULE System(const wchar_t* name)
        {
            return LoadLibraryExW(name, nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
        }

        inline HRESULT SetDwmAttribute(HWND window, DWORD attribute, const void* value, DWORD size)
        {
            using SetAttributeFn = HRESULT(WINAPI*)(HWND, DWORD, LPCVOID, DWORD);
            static auto setAttribute = []() -> SetAttributeFn
            {
                auto dwm = System(L"dwmapi.dll");
                return dwm ? reinterpret_cast<SetAttributeFn>(GetProcAddress(dwm, "DwmSetWindowAttribute")) : nullptr;
            }();
            return setAttribute && window ? setAttribute(window, attribute, value, size) : E_NOTIMPL;
        }

        // The window size each placed window needs (Windows clamps windows to the screen otherwise)
        struct Allowed
        {
            HWND window = nullptr;
            LONG width = 0, height = 0;
            bool following = false, placed = false, moving = false, framed = false, marked = false, hiddenBorder = false;
        };

        inline Allowed* AllowedFor(HWND window, bool add)
        {
            static thread_local Allowed allowed[8];
            for (auto& a : allowed)
                if (a.window == window)
                    return &a;
            if (add)
                for (auto& a : allowed)
                    if (!a.window || !IsWindow(a.window))
                    {
                        a = { window, 0, 0 };
                        return &a;
                    }
            return nullptr;
        }

        inline LRESULT CALLBACK Subclass(HWND window, UINT message, WPARAM wParam, LPARAM lParam, UINT_PTR, DWORD_PTR);

        inline void AllowSize(HWND window, LONG width, LONG height)
        {
            using SetWindowSubclassFn = BOOL(WINAPI*)(HWND, SUBCLASSPROC, UINT_PTR, DWORD_PTR);
            static auto setWindowSubclass = reinterpret_cast<SetWindowSubclassFn>(GetProcAddress(System(L"comctl32.dll"), "SetWindowSubclass"));
            auto a = AllowedFor(window, true);
            if (!a || !setWindowSubclass)
                return;
            a->width = width;
            a->height = height;
            setWindowSubclass(window, &Subclass, 0x46465753, reinterpret_cast<DWORD_PTR>(a));
        }

        // Tells the shell the window is fullscreen (the taskbar hides) or not
        inline void MarkFullscreen(HWND window, bool fullscreen)
        {
            using CoInitializeExFn = HRESULT(WINAPI*)(LPVOID, DWORD);
            using CoCreateInstanceFn = HRESULT(WINAPI*)(REFCLSID, LPUNKNOWN, DWORD, REFIID, LPVOID*);
            using CoUninitializeFn = void(WINAPI*)();
            static auto ole = System(L"ole32.dll");
            static auto coInitializeEx = ole ? reinterpret_cast<CoInitializeExFn>(GetProcAddress(ole, "CoInitializeEx")) : nullptr;
            static auto coCreateInstance = ole ? reinterpret_cast<CoCreateInstanceFn>(GetProcAddress(ole, "CoCreateInstance")) : nullptr;
            static auto coUninitialize = ole ? reinterpret_cast<CoUninitializeFn>(GetProcAddress(ole, "CoUninitialize")) : nullptr;
            if (!coInitializeEx || !coCreateInstance || !coUninitialize)
                return;
            HRESULT init = coInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
            ITaskbarList2* taskbar = nullptr;
            if (SUCCEEDED(coCreateInstance(__uuidof(TaskbarList), nullptr, CLSCTX_INPROC_SERVER, __uuidof(ITaskbarList2), reinterpret_cast<void**>(&taskbar))) && taskbar)
            {
                if (SUCCEEDED(taskbar->HrInit()))
                    taskbar->MarkFullscreenWindow(window, fullscreen ? TRUE : FALSE);
                taskbar->Release();
            }
            if (SUCCEEDED(init))
                coUninitialize();
        }

        // Windows 11's 1-pixel window border: no colour (none) or the system's
        inline void BorderColor(HWND window, bool none)
        {
            constexpr DWORD DWMWA_BORDER_COLOR_ = 34;
            COLORREF color = none ? 0xFFFFFFFE : 0xFFFFFFFF;    // DWMWA_COLOR_NONE, DWMWA_COLOR_DEFAULT
            SetDwmAttribute(window, DWMWA_BORDER_COLOR_, &color, sizeof(color));
        }
    }

    // The window rect for a client area of clientWidth x clientHeight on a monitor (its full rect, rcMonitor)
    inline RECT WindowRect(const RECT& monitor, LONG clientWidth, LONG clientHeight, const Frame& frame)
    {
        LONG monitorWidth = monitor.right - monitor.left;
        LONG monitorHeight = monitor.bottom - monitor.top;
        RECT client{};
        if (clientWidth == monitorWidth && clientHeight == monitorHeight)
        {
            // As big as the screen: the client area is the monitor, the frame lies outside it
            client = monitor;
        }
        else
        {
            LONG width = clientWidth + frame.Width();
            LONG height = clientHeight + frame.Height();
            // Centered; a window taller or wider than the monitor keeps its client area centered instead
            LONG x = width <= monitorWidth ? monitor.left + (monitorWidth - width) / 2 - frame.left : monitor.left + (monitorWidth - clientWidth) / 2;
            LONG y = height <= monitorHeight ? monitor.top + (monitorHeight - height) / 2 - frame.top : monitor.top + (monitorHeight - clientHeight) / 2;
            client = { x, y, x + clientWidth, y + clientHeight };
        }
        return { client.left + frame.left, client.top + frame.top, client.right + frame.right, client.bottom + frame.bottom };
    }

    // The DPI the window's coordinates are in (the system's for a system-aware process)
    inline UINT DpiOf(HWND window)
    {
        using GetDpiForWindowFn = UINT(WINAPI*)(HWND);
        static auto getDpiForWindow = reinterpret_cast<GetDpiForWindowFn>(GetProcAddress(GetModuleHandleW(L"user32.dll"), "GetDpiForWindow"));
        if (getDpiForWindow && window)
            if (auto dpi = getDpiForWindow(window))
                return dpi;
        HDC dc = GetDC(nullptr);
        UINT dpi = dc ? UINT(GetDeviceCaps(dc, LOGPIXELSX)) : 96;
        if (dc)
            ReleaseDC(nullptr, dc);
        return dpi ? dpi : 96;
    }

    // The frame of a window style at a DPI
    inline Frame FrameOf(DWORD style, DWORD exStyle, UINT dpi)
    {
        using AdjustForDpiFn = BOOL(WINAPI*)(LPRECT, DWORD, BOOL, DWORD, UINT);
        static auto adjustForDpi = reinterpret_cast<AdjustForDpiFn>(GetProcAddress(GetModuleHandleW(L"user32.dll"), "AdjustWindowRectExForDpi"));
        RECT rect{};
        // WS_OVERLAPPED is 0: a window without a caption gets no frame from it
        style &= ~(WS_MAXIMIZE | WS_MINIMIZE);
        if (!(adjustForDpi && adjustForDpi(&rect, style, FALSE, exStyle, dpi)))
            AdjustWindowRectEx(&rect, style, FALSE, exStyle);
        return { rect.left, rect.top, rect.right, rect.bottom };
    }

    inline Frame FrameOf(HWND window)
    {
        return FrameOf(DWORD(GetWindowLongW(window, GWL_STYLE)), DWORD(GetWindowLongW(window, GWL_EXSTYLE)), DpiOf(window));
    }

    inline RECT MonitorRect(HWND window, HMONITOR preferred = nullptr)
    {
        MONITORINFO info{ sizeof(info) };
        if (!preferred || !GetMonitorInfoW(preferred, &info))
            GetMonitorInfoW(MonitorFromWindow(window, MONITOR_DEFAULTTONEAREST), &info);
        return info.rcMonitor;
    }

    // No rounded corners (Windows 11); true when DWM took it
    inline bool SquareCorners(HWND window)
    {
        constexpr DWORD DWMWA_WINDOW_CORNER_PREFERENCE_ = 33;
        int preference = 1;     // DWMWCP_DONOTROUND
        return SUCCEEDED(detail::SetDwmAttribute(window, DWMWA_WINDOW_CORNER_PREFERENCE_, &preference, sizeof(preference)));
    }

    // Whether a window rect is the desktop-size placement: its client area is the whole monitor
    inline bool CoversMonitor(const RECT& monitor, LONG clientWidth, LONG clientHeight)
    {
        return clientWidth == monitor.right - monitor.left && clientHeight == monitor.bottom - monitor.top;
    }

    namespace detail
    {
        inline void UpdateShell(Allowed& state, bool inactive = false)
        {
            HWND window = state.window;
            RECT client{};
            bool covering = (state.following || state.placed) && IsWindowVisible(window) && !IsIconic(window) && !IsZoomed(window) &&
                GetClientRect(window, &client);
            if (covering)
            {
                MapWindowPoints(window, nullptr, reinterpret_cast<POINT*>(&client), 2);
                auto monitor = MonitorRect(window);
                covering = EqualRect(&client, &monitor);
            }
            bool hide = covering && FrameOf(window).Height() > 0;
            if (hide != state.hiddenBorder)
                BorderColor(window, state.hiddenBorder = hide);
            bool mark = covering && !inactive && GetForegroundWindow() == window;
            if (mark != state.marked)
                MarkFullscreen(window, state.marked = mark);
        }

        inline LRESULT CALLBACK Subclass(HWND window, UINT message, WPARAM wParam, LPARAM lParam, UINT_PTR, DWORD_PTR data)
        {
            using DefSubclassProcFn = LRESULT(WINAPI*)(HWND, UINT, WPARAM, LPARAM);
            static auto defSubclassProc = reinterpret_cast<DefSubclassProcFn>(GetProcAddress(System(L"comctl32.dll"), "DefSubclassProc"));
            auto& state = *reinterpret_cast<Allowed*>(data);
            if (message == WM_ENTERSIZEMOVE)
                state.moving = true;
            if (message == WM_NCDESTROY)
            {
                state.following = state.placed = false;
                UpdateShell(state);
                state = {};
            }
            LRESULT result = defSubclassProc(window, message, wParam, lParam);
            if (state.window != window)
                return result;

            if (message == WM_STYLECHANGED)
            {
                SquareCorners(window);
                auto style = reinterpret_cast<STYLESTRUCT*>(lParam);
                if (wParam == WPARAM(GWL_STYLE))
                    state.framed = (style->styleNew & WS_CAPTION) == WS_CAPTION &&
                        (state.framed || (style->styleOld & WS_CAPTION) != WS_CAPTION);
            }
            if (message == WM_EXITSIZEMOVE)
                state.moving = false;
            if (message == WM_GETMINMAXINFO && !state.moving)
            {
                auto info = reinterpret_cast<MINMAXINFO*>(lParam);
                LONG width = state.width, height = state.height;
                if (state.following)
                {
                    auto monitor = MonitorRect(window);
                    auto frame = FrameOf(window);
                    width = (std::max)(width, monitor.right - monitor.left + frame.Width());
                    height = (std::max)(height, monitor.bottom - monitor.top + frame.Height());
                }
                info->ptMaxTrackSize.x = (std::max)(info->ptMaxTrackSize.x, width);
                info->ptMaxTrackSize.y = (std::max)(info->ptMaxTrackSize.y, height);
            }
            if (!state.following && !state.placed)
                return result;

            // Adjust the pending move in place. A second SetWindowPos here can recurse into the game.
            if (message == WM_WINDOWPOSCHANGING && state.following && !state.moving && !IsIconic(window) && !IsZoomed(window))
            {
                auto pos = reinterpret_cast<WINDOWPOS*>(lParam);
                RECT rect{};
                GetWindowRect(window, &rect);
                LONG x = pos->flags & SWP_NOMOVE ? rect.left : pos->x;
                LONG y = pos->flags & SWP_NOMOVE ? rect.top : pos->y;
                LONG width = pos->flags & SWP_NOSIZE ? rect.right - rect.left : pos->cx;
                LONG height = pos->flags & SWP_NOSIZE ? rect.bottom - rect.top : pos->cy;
                RECT target{ x, y, x + width, y + height };
                auto monitor = MonitorRect(window, MonitorFromRect(&target, MONITOR_DEFAULTTONEAREST));
                auto frame = FrameOf(window);
                // A desktop-size window that gets its frame back keeps its size as the client area
                if (state.framed && CoversMonitor(monitor, width, height))
                {
                    pos->flags &= ~SWP_NOSIZE;
                    pos->cx = width += frame.Width();
                    pos->cy = height += frame.Height();
                }
                state.framed = false;
                if (CoversMonitor(monitor, width - frame.Width(), height - frame.Height()))
                {
                    pos->flags &= ~SWP_NOMOVE;
                    pos->x = monitor.left + frame.left;
                    pos->y = monitor.top + frame.top;
                }
                // A smaller size at the corner of the desktop size would leave the title bar outside the screen
                else if (frame.Height() && !(pos->flags & SWP_NOSIZE) && x == monitor.left + frame.left && y == monitor.top + frame.top)
                {
                    auto placed = WindowRect(monitor, width - frame.Width(), height - frame.Height(), frame);
                    pos->flags &= ~SWP_NOMOVE;
                    pos->x = placed.left;
                    pos->y = placed.top;
                }
            }
            if (message == WM_WINDOWPOSCHANGED || message == WM_ACTIVATE || message == WM_EXITSIZEMOVE)
                UpdateShell(state, message == WM_ACTIVATE && LOWORD(wParam) == WA_INACTIVE);
            return result;
        }
    }

    // Call on the window thread when the game creates the window and when it enters or leaves exclusive mode.
    inline void Follow(HWND window, bool exclusive = false)
    {
        if (!window)
            return;
        SquareCorners(window);
        if (GetWindowThreadProcessId(window, nullptr) != GetCurrentThreadId())
            return;
        if (exclusive || !detail::AllowedFor(window, false))
            detail::AllowSize(window, 0, 0);
        auto state = detail::AllowedFor(window, false);
        if (!state)
            return;
        state->following = !exclusive;
        RECT rect{};
        if (!exclusive && !IsIconic(window) && !IsZoomed(window) && GetWindowRect(window, &rect))
        {
            auto monitor = MonitorRect(window);
            auto frame = FrameOf(window);
            LONG width = rect.right - rect.left, height = rect.bottom - rect.top;
            // Windows cuts the height of a new window with a frame to a little more than the screen
            if (frame.Height() && width - frame.Width() == monitor.right - monitor.left && height == GetSystemMetrics(SM_CYMAXTRACK))
                height = monitor.bottom - monitor.top + frame.Height();
            if (CoversMonitor(monitor, width - frame.Width(), height - frame.Height()))
                SetWindowPos(window, nullptr, monitor.left + frame.left, monitor.top + frame.top, width, height, SWP_NOZORDER | SWP_NOACTIVATE);
        }
        detail::UpdateShell(*state);
    }

    // For an engine that imports CreateWindowExW for its game window. Creation itself can already clamp the height.
    inline HWND WINAPI CreateGameWindow(DWORD exStyle, LPCWSTR type, LPCWSTR title, DWORD style, int x, int y,
        int width, int height, HWND parent, HMENU menu, HINSTANCE instance, LPVOID parameter)
    {
        HWND window = CreateWindowExW(exStyle, type, title, style, x, y, width, height, parent, menu, instance, parameter);
        if (!window || parent || menu || (style & WS_CHILD) || (exStyle & WS_EX_TOOLWINDOW))
            return window;
        Follow(window);
        auto monitor = MonitorRect(window);
        auto frame = FrameOf(window);
        if (width > 0 && height > 0 && frame.Height() && !IsIconic(window) && !IsZoomed(window) &&
            CoversMonitor(monitor, width - frame.Width(), height - frame.Height()))
            SetWindowPos(window, nullptr, monitor.left + frame.left, monitor.top + frame.top, width, height, SWP_NOZORDER | SWP_NOACTIVATE);
        return window;
    }

    namespace detail
    {
        inline const wchar_t* followedClass = nullptr;

        inline void CALLBACK WindowCreated(HWINEVENTHOOK, DWORD, HWND window, LONG object, LONG child, DWORD, DWORD)
        {
            wchar_t name[64]{};
            if (object == OBJID_WINDOW && !child && GetClassNameW(window, name, 64) && !lstrcmpW(name, followedClass))
                Follow(window);
        }
    }

    // For a game whose window creation can't be hooked where it is called: follows the window of this class (at most 63
    // characters, the string stays valid) from its creation, on its own thread. Call it once, before that window exists,
    // on a thread that lives as long as the game.
    inline void FollowClass(const wchar_t* name)
    {
        detail::followedClass = name;
        HMODULE module = nullptr;
        GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
            reinterpret_cast<LPCWSTR>(&detail::WindowCreated), &module);
        SetWinEventHook(EVENT_OBJECT_CREATE, EVENT_OBJECT_CREATE, module, detail::WindowCreated, GetCurrentProcessId(), 0,
            WINEVENT_INCONTEXT);
    }

    // Places a window with its current style for a client area of clientWidth x clientHeight on its monitor; returns the
    // window rect it was given. A preferred monitor preserves the display selected before a mode switch temporarily
    // moved the window; an invalid handle falls back to the window's monitor. Call it on the window's thread, outside
    // the loader lock (it initializes COM there when needed).
    inline RECT Place(HWND window, LONG clientWidth, LONG clientHeight, BOOL repaint = TRUE, HMONITOR preferred = nullptr)
    {
        auto monitor = MonitorRect(window, preferred);
        auto frame = FrameOf(window);
        auto rect = WindowRect(monitor, clientWidth, clientHeight, frame);
        detail::AllowSize(window, rect.right - rect.left, rect.bottom - rect.top);
        MoveWindow(window, rect.left, rect.top, rect.right - rect.left, rect.bottom - rect.top, repaint);
        SquareCorners(window);
        // At desktop size the taskbar stays behind the window while it is active, and a frame's 1-pixel border gets no
        // colour so no line shows at the screen's edges
        auto state = detail::AllowedFor(window, false);
        if (state && GetWindowThreadProcessId(window, nullptr) == GetCurrentThreadId())
        {
            state->placed = true;
            detail::UpdateShell(*state);
        }
        else
        {
            // Placed from another thread, the window's activation can't be followed
            bool desktopSize = CoversMonitor(monitor, clientWidth, clientHeight);
            detail::BorderColor(window, desktopSize && frame.Height() > 0);
            detail::MarkFullscreen(window, desktopSize);
        }
        return rect;
    }

    // The window isn't placed any more (exclusive fullscreen): the shell's and DWM's defaults again
    inline void Unplace(HWND window)
    {
        if (auto state = detail::AllowedFor(window, false))
            state->placed = state->marked = state->hiddenBorder = false;
        detail::BorderColor(window, false);
        detail::MarkFullscreen(window, false);
    }
}
