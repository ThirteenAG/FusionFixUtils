# In-game overlay

Open the fullscreen developer menu with **Ctrl+F10** or **Back + Start** in a Debug build. The game
keeps rendering behind the menu. The overlay consumes game input while open. Press **Esc** or **B** to
back out of a control, popup or search, then close the menu.

Plugins appear across the top in FusionFixHub order, host first. Their pages appear underneath, including
**Advanced** for editor and file-only settings and **Compatibility** for workarounds. The last two group
settings by file section. Empty groups and pages are omitted. Additional tabs such as Debug appear when
the fix registers them. The active tab stays visible as the row fills up.

| Action | Keyboard or mouse | Controller |
|---|---|---|
| Change plugin or extension tab | Q / E or click a tab | LB / RB |
| Show only the focused row, in the corner, to watch the game while changing it (again for the whole menu) | H | Back |
| Change page | PgUp / PgDn or click a page | L3 / R3, also LT / RT when available |
| Focus a row | Hover or Up / Down | D-pad or left stick |
| Change a value | Left / Right, click arrows or drag a slider | Left / Right |
| Open a list or confirm | Enter or click the value | A |
| Reset the focused setting | Delete | X |
| Open row actions | Right-click | Y |
| Search all plugins by name or id | Ctrl+F | Select the search field |
| Review a page reset or global reset | F7 or F6 | Select the footer button |

The right pane shows the description, default, id, restart requirements and any difference between
saved and running values. A diamond marks a modified value. **R** means a restart is required and **R!**
means a restart is pending. **file** rows are read-only. Row actions include copying the id or saved value
and choosing special or suggested values. Use **View** for ids, group expansion and dark or light colors.
The default is dark.

The preset selector applies to its plugin. Presets and bulk resets show a list of changes before applying.
Resets skip unavailable and file-only settings. The overlay reads saved choices from the file and sends
edits through the plugin's runtime interface as described in [ASI Settings](../asi_settings/SPEC.md).

The right side shows the running game: **View > Game in a frame** (the default) shows the whole picture in a
frame above the description, **Game beside the options** leaves the right side undarkened. Without a copy of the
frame the overlay does the second; pages with details of their own keep the whole column for them.

## Debug builds only

The overlay exists only in builds that define `ASI_OVERLAY`; the fixes define it for their Debug configurations and
compile and link ImGui only there. Without it, `Overlay.hpp` and the renderers' headers include
`Disabled.hpp`: the same classes with empty inline functions (`IsOpen()`/`BlocksInput()` are constant `false`,
`Present`, `Message`, `Gamepad` do nothing, `AddPage`/`AddRows`/`AddMenu` drop the draw function without calling it).
So release builds have no ImGui, no hotkey or pad handling, no drawing and no supporter check, and code that registers
pages needs no `#ifdef`. Code that calls ImGui itself, or hooks only to feed the overlay, goes inside
`#ifdef ASI_OVERLAY`.

The hotkey is `Overlay::hotkey` (a virtual-key code, default `VK_F10`) with `Overlay::hotkeyCtrl` (default `true`:
Ctrl must be held).

- `Overlay.hpp`: the window, input and the UI. `OverlayD3D8.hpp` / `OverlayD3D9.hpp` / `OverlayD3D11.hpp` / `OverlayD3D12.hpp` / `OverlayOpenGL.hpp` / `OverlayVulkan.hpp`: the renderers.
- `OverlaySoftware.hpp` draws into the final image of games with no 3D device. Call
  `SoftwareOverlay::Present(hwnd, module, bits, pitch, width, height, red, green, blue)` after scaling.
  Supply RGB masks for 32-bit, RGB565 or RGB555 pixels. Point `bits` at the top row and use a negative
  byte pitch for bottom-up images. Initialize once before routing messages. While closed, skip the
  surface lock and pixel conversion. ImGui owns the texture pixels.
- `Supporter.hpp`: the supporter token check and the panel's texts (below).
- `SettingsModel.hpp`: the model without ImGui (pages in the hub's order, presets, saved vs running values, search).
- `Extensions.hpp`: the registry of extra pages, rows and menus (below).

## OpenGL and Vulkan

Use the same Win32 backend, window messages, module handle and input routing as the Direct3D overlays.
Call the renderer on the presentation thread even while closed so the window can receive Ctrl+F10.
Serialize overlay calls and keep one active renderer per plugin.

For OpenGL 3.0 or later, compile `overlay/OverlayOpenGL.cpp` once with the ImGui include path and link
`opengl32`. That file includes the OpenGL 3 backend. Call `OpenGLOverlay::Present(dc, module)` just
before SwapBuffers with the double-buffered window context current. The optional third argument
selects a separate input window. Call `ShutdownRenderer()` with the old context current before
switching or deleting it. If the context has already been lost, call `ContextLost()` to discard CPU
state without deleting object names in a different context.

For Vulkan, compile `imgui_impl_vulkan.cpp` with `IMGUI_IMPL_VULKAN_NO_PROTOTYPES` and include
the Vulkan headers in `overlay/vulkan-headers` (add that folder to the include directories). No SDK or loader
import library is required. Fill `VulkanOverlay::Target` from the graphics queue and swapchain creation
calls and the actual image list. Set `Target::usage` to the original `imageUsage`. The framed view
requires `VK_IMAGE_USAGE_TRANSFER_SRC_BIT`. Leave the game's usage unchanged. Resolve device functions through vkGetDeviceProcAddr and fall back to
vkGetInstanceProcAddr for instance functions. Use one unprotected color-attachment swapchain with
the same graphics and present queue. Skip other presents.

After transitioning to PRESENT_SRC_KHR and before vkQueuePresentKHR, call
`Present(hwnd, module, target, imageIndex, waits, presentingQueue)`. If it returns a semaphore, pass
a local copy of the present info with that single wait in place of the original waits. Otherwise
pass the original info unchanged. Keep queue access serialized. Call `BeforeReset()` before destroying
the swapchain and `ShutdownRenderer()` before destroying the logical device. The render pass needs
no optional device features. Tests read back real back buffers and report availability of validation
and synchronization validation.

## Supporter check

When the overlay opens it reads `%LOCALAPPDATA%\FusionFixHub\supporter.token`, the token FusionFixHub keeps for a
signed-in supporter (fusionfix.io signs it; the hub renews it whenever it runs and removes it on sign-out or when the
support ends), and checks it offline (`Supporter.hpp`: ECDSA P-256 with the public keys in `supporter::Keys`, Windows'
CNG loaded from System32 at the first open; expiry). Valid: the overlay as described here. Missing, changed, signed
with another key or expired: a small panel instead, saying what the overlay is, how to get it (sign in to
FusionFixHub; a button to the supporters page) and that settings can still be changed in the settings file with any
text editor or in FusionFixHub's text editor. Nothing happens before the first open, and nothing goes online.

- `Overlay::supporterFile` / `Overlay::supporterKeys`: where the token is and which keys sign it (tests set their own).
- `ShowsSupporterPanel()`, `SupporterStatus()`: what the last open found.
- Builds may define `ASI_OVERLAY_NO_SUPPORTER_CHECK`: the overlay opens without a token.
- The token's format: the comment at the top of `Supporter.hpp`.

## Extending the overlay

Fixes add their own pages (debug tools, toggles, readouts, game-specific pages), rows on a settings page and items
in the menu bar. Register from any thread, at any time (a fix's init is fine); the overlay shows what exists when it
draws. Each fix DLL has its own registry.

```cpp
#include <overlay/OverlayD3D9.hpp>   // or OverlayD3D11.hpp

static bool freeze = false;
static float speed = 1.0f;

// A page under its own tab ("Debug", "Tools", ...) or a plugin id
asi_overlay::Overlay::AddPage("Debug", "Camera", [](asi_overlay::OverlayUI& ui)
{
    ui.Toggle("Freeze camera", freeze, "Stops the camera where it is");
    ui.Percent("Speed", speed, 0.1f, 4.0f); // 1 is shown as 100%
    ui.Slider("Time of day", hours, 0.0f, 23.98f, 1.0f / 60.0f, asi_debug::FormatTime(hours)); // 23.75 is shown as 23:45
    if (ui.Button("Teleport to marker", "Moves the player to the map marker", "Go")) { /* ... */ }
    ui.Value("Vehicle", "Banshee"); // click, Enter or Ctrl+C copies it
    if (ui.Coordinates("Position", x, y, z)) { /* typed or pasted */ }
    if (ui.Section("More"))
        ImGui::TextUnformatted("Raw ImGui works too: the overlay's context is current.");
});

// Rows on an existing settings page: plugin id, page id ("advanced"/"compatibility" for those),
// where (Top, Bottom, BeforeGroup, AfterGroup) and the group's title (as shown, or the file section)
asi_overlay::Overlay::AddRows("GTAIV.EFLC.FusionFix", "graphics", [](asi_overlay::OverlayUI& ui)
{
    ui.Value("Shadow cascades", "4");
}, asi_overlay::Where::Bottom);

// Items in a menu of the menu bar (menus of the same name are merged)
asi_overlay::Overlay::AddMenu("Debug", [](asi_overlay::OverlayUI&)
{
    if (ImGui::MenuItem("Reload shaders")) { /* ... */ }
});
```

For a preview or custom inspector, pass a second draw function after the order key. It runs in the
right pane after the description. Use `AddFullPage` for editors that lay out their own columns.
Both callbacks use the same render thread and error handling as regular pages.

```cpp
asi_overlay::Overlay::AddPage("Tools", "Capture", drawControls, 0, drawPreview);
asi_overlay::Overlay::AddFullPage("Shaders", "Source", drawEditor);
```

- Each registration takes an optional order key (smaller first; equal keys keep the registration order) and returns an
  id for `asi_overlay::Overlay::Remove(id)`.
- The draw function runs on the render thread inside the overlay's frame, only while that page/menu is shown.
- A function that throws (or crashes) is switched off and its page shows the error; the game goes on.
- The overlay saves nothing for extensions: keep your state yourself (statics, your own objects, your settings).
- Show values the way people read them: a clock for the time, percent for a factor, names for numbered choices, units for
  distances and angles. `Percent` and the `Slider` that takes a step and the text to show are there for that.
- `OverlayUI` helpers: `Toggle`, `Slider`, `Percent`, `SliderInt`, `Combo`, `Button`, `Value`, `Coordinates`, `Text`, `Section`, `Separator`,
  `Hint` (the details pane text for the last item), `LabelWidth`/`ControlWidth` for your own rows. `Button` takes the
  button's text as its third argument ("Open >" without it, for a row that opens something).
- `overlay.SelectPage(id)` shows a page by the id its `AddPage` returned.

## Debug menu and free camera

`overlay/Debug.hpp` and `overlay/DebugPage.hpp` give every fix the same debug tools. Without `ASI_OVERLAY` everything
in them is an empty inline function.

- **Free camera (Ctrl+B).** The fix finds where the game hands the view to the renderer (eye, forward/target, up,
  FOV) and calls `asi_debug::FreeCamera::Update(dt, position, forward, up, &fov)` there with the game's values; while
  flying it returns true and the values are the camera's, to write back. Keys: WASD, E/Space up, Q/C down, Shift
  faster, Alt slower, arrows look; the mouse looks; pad: left stick moves, right stick looks, triggers up/down, RB
  faster, LB slower. Set `FreeCamera::speed` and `FreeCamera::maxSpeed` for the game's units, `rightHanded` for its
  axes and `FreeCamera::window` to the game window. Pass the game window's messages to `FreeCamera::Message` before
  the game sees them (keys, raw mouse) and stop the game's own input while `FreeCamera::BlocksGameInput()`.
- **Debug menu.** `asi_debug::AddMenuPage()` adds the "Debug menu" page to the overlay (opened with Ctrl+F10 as always).
  It shows the camera's settings and whatever the fix provides: `Menu::SetTime`, `SetWeather`, `SetTeleport` and
  `SetSpeed`. The page runs on the render thread: a setter that changes game state should queue the change and apply it
  on the game's own thread.
- **Hooks stack.** Other mods (debug menus, trainers) must keep working with a Debug build: hook with SafetyHook
  inline hooks, or replace a table entry and call the previous one, never assume to be first.
- Camera updates may run on several worker threads at once (Resident Evil 5 does): fly only the view that is shown
  (the first viewport's camera) and keep any per-update state free of races.

## Shaders (D3D8, D3D9, D3D10 and D3D11)

For D3D8 and D3D9 builds with `ASI_OVERLAY`, include the appropriate device SDK header, then
`overlay/shaders/Page.hpp`. Attach immediately after successful device creation, before giving the device
to the game. Use one of these calls in the corresponding renderer translation unit.

```cpp
asi_overlay::shaders::Attach8(device8);
asi_overlay::shaders::Attach<IDirect3DVertexShader9*, IDirect3DPixelShader9*>(device9);
```

By default the extension counts frames at device Present. For a renderer with its own Present callback,
pass `true` as the second argument at creation and call the same function with `(device9, true, true)` at
each frame boundary. This also follows device and method-table changes. Install the renderer hooks first.
With SafetyHook available, D3D9 intercepts distinct method implementations to catch cached calls.
Other methods chain the previous table entries. Keep the fix loaded for the life of the process.
If the host destroys or replaces a device while edits are active, call
`asi_overlay::shaders::Capture<IDirect3DDevice9, IDirect3DVertexShader9*, IDirect3DPixelShader9*>::Detach(device9)`
or `asi_overlay::shaders::Capture<IDirect3DDevice8, DWORD, DWORD>::Detach(device8)` before final release
to drop replacements and their references to the device.
With no `ASI_OVERLAY` the headers are empty, so guard the include and attachment calls.

For D3D11 include `overlay/shaders/Device11.hpp`. Attach at successful creation and before drawing
the overlay on each real Present. Skip `DXGI_PRESENT_TEST`. Keep the scope around the overlay draw so its
own shader creations stay out of the editor.

```cpp
#ifdef ASI_OVERLAY
asi_overlay::shaders::Attach11(device11); // or Attach11(swapChain) at creation
#endif

// In the existing Present callback
#ifdef ASI_OVERLAY
asi_overlay::shaders::Attach11(swapChain, true);
asi_overlay::shaders::OverlayPass pass;
#endif
overlay.Present(swapChain, module);
```

For D3D10 include `overlay/shaders/Device10.hpp`, call `Attach10(device10)` at creation and
`Attach10(device10, true)` at Present in the same namespace. Both DXBC backends retain devices and
unique shader objects. Before destroying a device, stop recording and call `Capture10::Detach(device10)`
or `Capture11::Detach(device11)`. The method hooks require a process-lifetime host.

Open **Debug → Shaders**. Creation order, profile and CRC32 identify each entry. Draw counts cover the
last completed frame and start when the page first opens. Filter by part of the hash or **Used this frame**.
On D3D8 and D3D9, select an entry for its assembly and sampled values of literal float registers.
Relative indexing and constants defined inside the program cannot be resolved from device registers alone.
**Hide draws** skips draws with that shader until unchecked or reverted.

On D3D8 and D3D9, edit assembly in place. D3D9 also accepts **HLSL** for shader models 2 and 3.
D3D10 and D3D11 show read-only **Original disassembly** and accept HLSL edits. Write a `main`
function for the displayed profile, preserving the stage interface and resource bindings.
**Constant buffers** shows reflected slots, names, byte offsets and sizes from the original shader.
Stripped bytecode can lack this metadata. The page does not read live buffer contents.

D3D10 tracks vertex, geometry and pixel shaders. D3D11 also tracks hull, domain and compute shaders.
Compute counts are dispatches. Deferred draws count once per command-list execution, including replays.
Editing or hiding affects new recordings. Finished lists keep the programs recorded into them.

**Apply** compiles and redirects bindings. A failed edit leaves the previous program
in place. **Revert** restores the original and clears the hide flag. It leaves files on disk.
**Save** writes the editor text to `FusionFixShaders/<CRC32>.asm` or `.hlsl` beside the game executable.
**Load** reads it into the editor. The newest file wins, with HLSL first on a timestamp tie.
At startup, matching creations automatically try saved overrides. Move both files out to disable persistence.

Disassembly, HLSL and assembly use the system shader compiler (`d3dcompiler_47.dll`). For shader model 1
the editor tries the installed system D3DX9 assembler first and falls back to the compiler. D3D8 vertex
replacements reuse the original declaration and usage. Fixed-function vertex formats have no code to edit.
