# Architecture

TaskTile is a single native process with three windows and no helper processes.

```
TaskTile.exe
 ├─ MessageWindow      hidden, receives TaskbarCreated / settings change / second instance
 ├─ TileWindow         layered, WS_EX_NOACTIVATE, WS_EX_TOOLWINDOW, topmost
 ├─ LauncherWindow     layered popup, activated while open
 └─ SettingsWindow     ordinary framed window, custom-drawn client area
```

## Layers

| Folder | Responsibility |
| --- | --- |
| `src/common` | UTF-8/UTF-16 conversion, Windows error text, DPI helpers, GUIDs |
| `src/core` | `Settings` model + validation, `AppEntry`/`AppList` (add, dedupe, reorder) |
| `src/storage` | `DataStore` (portable `Data\` layout, atomic writes, backups, logs), JSON (de)serialisation |
| `src/platform` | Shell launching, shortcut metadata, icon extraction, taskbar geometry, startup registration, single instance, full-screen watcher, OLE drop target, theme/accent |
| `src/ui` | Direct2D/DirectWrite drawing, vector glyphs, the three windows, native menus and small dialogs |
| `src/app` | `Application`: wiring, message routing, commands, persistence |

## Rendering

The tile and the launcher are **layered windows painted with Direct2D on a 32bpp premultiplied
DIB** and presented with `UpdateLayeredWindow`. That gives true per-pixel alpha (rounded
corners, translucency, a soft glow) without DWM blur cost, without `WS_EX_NOREDIRECTIONBITMAP`
+ DirectComposition complexity, and without a per-frame swap chain.

- `LayerSurface` owns the DIB, the memory DC and the `ID2D1DCRenderTarget`, and is resized only
  when the window size actually changes.
- Repaints happen on interaction only (hover animation, scrolling, opening/closing). There is
  no timer while idle and no animation tick when the animation has finished.
- The glow is a handful of concentric rounded strokes rather than a blur pass.
- Text is DirectWrite with the embedded MiSans faces; the format cache is keyed by
  (size, weight, alignment).
- The settings window draws straight into its `HDC` with a DC render target and clips the
  scrolling content area, so rows never paint over the page header.

## Input and focus

- The tile is `WS_EX_NOACTIVATE`, so clicking it never steals focus from the foreground app.
- The tile reports `HTTRANSPARENT` outside its body rectangle, so only the visible tile is
  clickable; the glow margin passes clicks to the desktop.
- The launcher *does* take focus while open (needed for Escape, arrow keys and outside-click
  dismissal). The previously active window is restored when the menu closes.
- Drag and drop uses OLE (`IDropTarget`) registered on both the tile and the launcher. Dropping
  on the tile opens the menu so the new entry is visible immediately. OLE *is not* plain COM:
  `CoInitializeEx` alone leaves `RegisterDragDrop` without a channel, every drop vanishes without
  an error, and `OleInitialize` is what makes the target reachable.

## The taskbar button

The pinned button is a window, not a shortcut: a 8x8 layered window (`TaskTile.Host`) with
`alpha = 1`, parked at `-32000,-32000` and carrying the process AppUserModel.ID. A real window
keeps the button alive across the shutter and the settings window, and the shell groups them as
one application.

Nothing the shell does on a click can be trusted as the toggle signal. Explorer activates a
window only when the app is *not* already in front, and once TaskTile is the foreground app a
click on its button produces no message at all - no activation, no `SIZE_MINIMIZED`. So the click
is detected directly: the message window registers raw mouse input with `RIDEV_INPUTSINK` (no
window, no hook, no latency on the desktop), a press that starts inside the taskbar rectangle is
remembered, and the release is compared against the button rectangle that UI Automation reports.
`ElementFromPoint` cannot answer that question - Windows 11 draws the task buttons in XAML
islands and the hit test comes back as the tray pane - so the rectangle is cached for three
seconds and refreshed with a descendants search keyed by `Appid: TaskTile.Launcher`.

Hovering shows nothing: the host window has an empty title, `DWMWA_FORCE_ICONIC_REPRESENTATION`
plus `DWMWA_DISALLOW_PEEK`/`DWMWA_EXCLUDED_FROM_PEEK` keep the shell from drawing a live
thumbnail of an invisible window, and `ITaskbarList3::SetThumbnailTooltip` clears the label.

Dismissal is handled by the launcher itself: a low-level mouse and keyboard hook is installed
only while the panel is open, so a click outside or `Escape` rolls it up immediately. A press
anywhere sets a gesture flag that stays set until the button comes back up, so the panel does not
close in the middle of a drag from Explorer.

## Launcher positioning and scaling

The shutter's width is `max(configured minimum, widest row)`; the row width is measured with
DirectWrite from the longest name at the configured font size plus the icon, its two insets and the
"missing" tag. Nothing is truncated and nothing is ellipsised: the panel grows instead.

`TaskbarMonitor` asks the shell for the taskbar rectangle (`SHAppBarMessage(ABM_GETTASKBARPOS)`)
and auto-hide state (`ABM_GETSTATE`), then combines that with `MonitorFromPoint` +
`GetMonitorInfo` for the primary monitor. The tile is anchored to the actual taskbar edge and
the launcher is anchored to the tile, then clamped into the work area. This matters for
auto-hide taskbars and non-bottom taskbars: anchoring to the *taskbar rect* rather than the
work area avoids both overlapping the reveal zone and floating in the middle of the screen.

DPI is per-monitor v2 (manifest). Every window scales from logical pixels through `MulDiv`
against the monitor DPI and handles `WM_DPICHANGED`, `WM_DISPLAYCHANGE`, `WM_SETTINGCHANGE`,
`WM_THEMECHANGED` and `WM_SYSCOLORCHANGE`.

## Full-screen behaviour

The tile is topmost but is hidden — and the menu closed — whenever the foreground window covers
its monitor. Detection uses a `SetWinEventHook(EVENT_SYSTEM_FOREGROUND)` watcher (out-of-context,
no injection) plus a geometry check against the monitor rect, ignoring shell windows and cloaked
windows. This costs nothing while nothing changes, and stops the tile from floating over games
and full-screen video.

## Taskbar integration

TaskTile does not inject into Explorer and does not register an AppBar. It uses what Windows
actually supports:

| Requirement | Mechanism |
| --- | --- |
| Icon on the taskbar with native size, survives restarts | a real `.lnk` in `%APPDATA%\...\Start Menu\Programs`, pinned by the user once |
| Clicking it starts or wakes the app | shortcut target is `TaskTile.exe --show`; a second launch forwards `WM_APP+1` to the running instance and exits |
| Right-click actions while the app is closed | `ICustomDestinationList` jump-list tasks: `--add`, `--settings`, `--quit` |
| Same identity for process, shortcut and jump list | `SetCurrentProcessExplicitAppUserModelID("TaskTile.Launcher")` + `PKEY_AppUserModel_ID` on the shortcut |
| Silent start at sign-in | `HKCU\...\Run` runs `TaskTile.exe --startup` |

`TaskbarPin` also exposes a best-effort `IsPinnedToTaskbar()`: it walks the pinned taskbar folder
and compares each shortcut's resolved target with the running executable. It is a report, not a
mechanism — Windows 11 ignores both the `taskbarpin` verb and shortcuts copied into that folder
(both verified on this machine), so pinning stays a one-time user action.

Launch commands:

| Command line | Effect |
| --- | --- |
| `--show` | open the shutter (the pinned shortcut) |
| `--startup` | stay silent, just run (the Run key) |
| `--add` | open the file picker and add the chosen apps |
| `--settings` | open Settings |
| `--quit` | exit the running instance |

## Shutter anchoring

The taskbar does not expose the rectangle of an individual pinned button, so the click position
is the anchor: `GetCursorPos` at launch, clamped inside the work area, with the panel's bottom
edge sitting `6dp` above the taskbar. Requests that did not come from the taskbar (Start menu,
jump list, second instance) fall back to the tray side. When the optional floating tile is
enabled, the panel anchors to the tile instead (`TaskbarMonitor::LauncherRect`).

The shutter animation is a clip-based unroll: the surface keeps its final size, the drawing is
clipped from the taskbar edge upwards while the window alpha fades in, so it reads as a blind
rolling down from under the taskbar. The earlier fade+scale path is kept for tile mode.

## Data

```
Data\
 ├─ Settings\settings.json     versioned settings (schemaVersion 1)
 ├─ Settings\window-state.json last taskbar edge + tile visibility (diagnostics)
 ├─ Apps\apps.json             ordered launcher entries
 ├─ Backups\                   five most recent per file + corrupt-* copies
 ├─ Logs\tasktile.log           rotating at 256 KB, one previous file
 └─ Icons\                     reserved for exported icons
```

Writes are atomic: temporary file → `ReplaceFile` (falling back to `MoveFileEx` with
`MOVEFILE_WRITE_THROUGH`). The previous file is copied into `Backups\` before every save.
Settings are validated (`SettingsSanitize`) on load and after every edit, so a hand-edited file
cannot put the app into an invalid state. If `Settings\settings.json` fails to parse it is kept
as `corrupt-settings-<timestamp>.json` and the newest backup is restored.

The `Data\` directory is resolved from `GetModuleFileNameW(nullptr)` — never from the current
working directory — and a write probe runs at startup. If the folder is not writable the user
gets a clear message; data is never silently redirected to AppData.

## Threads and COM

The UI is single-threaded. COM is initialised as a single apartment on the UI thread for the
shell calls (`IShellItemImageFactory`, `IShellLink`, `IDropTarget`). Icon extraction happens on
demand for the icon that is about to be drawn, and is bounded by an LRU cache
(`maxIconCacheSize`, default 128 entries), so a large list never extracts everything at once.

## Why these APIs

| Need | API | Why |
| --- | --- | --- |
| Frameless translucent tile/menu | `WS_EX_LAYERED` + `UpdateLayeredWindow` | per-pixel alpha, zero compositor setup, cheap for small surfaces |
| Rounded shapes, glow, text | Direct2D + DirectWrite | anti-aliased geometry and proper text shaping/hinting |
| Embedded typeface | `IDWriteFactory5` + in-memory font loader | no installation, no font files on disk |
| Icons | `IShellItemImageFactory` | real icons for shortcuts, packaged apps and documents |
| Launching | `ShellExecuteExW` | preserves `.lnk`/`.url` semantics and supports `runas` |
| Taskbar geometry | `SHAppBarMessage` | the only supported way to get the bar rect/edge/auto-hide |
| Startup | `HKCU\...\Run` | per-user, no elevation, no service |

## Deliberate non-choices

- No AppBar registration and no work-area reservation: TaskTile must not change the desktop
  layout, so it is a floating window, not a toolbar.
- No global keyboard hooks, no Explorer patches, no DLL injection, no tray icon, no service.
- No polling loops: every update is driven by a message or a short-lived animation timer.
