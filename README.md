**English** · [فارسی](README.fa.md)

<div align="center">

<img src="docs/images/icon-256.png" width="96" height="96" alt="TaskTile icon">

# TaskTile

**A pinned taskbar icon that unrolls a shutter of your applications — so the taskbar itself stays clean.**

[![Build](https://github.com/Mahantor/TaskTile/actions/workflows/build.yml/badge.svg?branch=main)](https://github.com/Mahantor/TaskTile/actions/workflows/build.yml)
[![Release](https://img.shields.io/github/v/release/Mahantor/TaskTile?sort=semver&display_name=tag)](https://github.com/Mahantor/TaskTile/releases)
[![Downloads](https://img.shields.io/github/downloads/Mahantor/TaskTile/total)](https://github.com/Mahantor/TaskTile/releases)
[![License: GPL-3.0-or-later](https://img.shields.io/badge/license-GPL--3.0--or--later-blue.svg)](LICENSE)
![Platform: Windows 11 x64](https://img.shields.io/badge/platform-Windows%2011%20x64-0078D4.svg)
![C++20 · Win32 · Direct2D](https://img.shields.io/badge/C%2B%2B20-Win32%20%C2%B7%20Direct2D-00599C.svg)

<img src="docs/images/launcher.gif" width="396" alt="TaskTile shutter unrolling with six applications and three pages">

</div>

TaskTile is a **single native executable** (about 2.3 MB) that sits on your Windows taskbar as an
ordinary pinned shortcut. Clicking that icon unrolls a compact, dark **shutter** of the
applications you chose, anchored just above the icon. Pick an app and the shutter rolls back up.

No Electron, no .NET runtime, no web view, no installer, no background service, no telemetry.

---

## Features

### The shutter
- The application list with **real extracted icons** — `.exe`, `.lnk` and `.url` targets are
  launched as shortcuts, so arguments, working directory and shell properties are preserved.
- **Up to nine independent screens** with a pager: drag rows to reorder, click an entry's badge
  to send it to the next screen, and manage each screen from the Applications page.
- **16 page-indicator designs** (beads) — in their own strip above the shutter or tucked under
  the command buttons — with their own bead colour and a "reopen on the last screen" option.
- A **command bar** at the foot of the shutter with four commands — Add, Refresh, Settings,
  Exit — drag them into any order.
- **Drag & drop** files and folders onto the shutter to add them; duplicates are rejected.
- Right-click a row: open, run as administrator, open file location, rename, change icon, refresh
  icon, remove. Right-click empty space: add application, refresh, settings, exit.
- Full **keyboard navigation** (arrows, Enter, Escape) and configurable close behaviour: after
  launch, on outside click, on Escape.
- Broken targets are flagged as **missing** in red and are never removed silently.

### Motion and looks
- **Seven opening animations** — Curtain, Slide, Pop, Spring, Bloom, Glide, Fade — with an
  adjustable duration (0 disables motion and closes instantly).
- **Theme**: follow Windows, or force Light / Dark.
- **Accent colour**: follow the Windows accent, a custom colour, separate accents for light and
  dark, or a hue that drifts over time.
- **Glow, transparency and corner radius** for the panel and its rows.
- **Scroll bar** styling: neutral, accent or custom colour, opacity, glow and width.
- **Typography**: interface font from the installed fonts (or your own added font files), item
  font, settings text scale and weight, item font size, and icon size up to 96 px.

### The settings window
- Nine pages: **General, Launcher, Appearance, Animation, Position, Performance, Applications,
  Screens, About** — every change is applied and saved immediately.
- **Live preview**: while settings is open, the shutter is shown as a live preview beside its
  icon, so width, fonts, colours, beads and animations can be judged on the real panel. The
  preview stays anchored to the icon, and clicking the taskbar icon brings the settings window
  back (even after it was minimised).
- **About** shows version, storage paths, the embedded typeface and live memory, GDI and USER
  object counts.

### Desktop integration
- **Pinned taskbar shortcut** with its own **jump list**: *Add applications…*, *Settings…*,
  *Exit TaskTile*.
- **Global shortcuts**: `Ctrl+Alt+Space` toggles the shutter, `Ctrl+Alt+,` opens settings.
- **Start with Windows**, start minimised, single instance, and an optional **floating tile**
  (the small always-there launcher above the taskbar).
- **Position** page: automatic taskbar detection, anchor side, horizontal and vertical offsets,
  "reposition now".
- Taskbar-aware placement: the shutter follows the taskbar edge and anchor point, and hides
  itself over full-screen applications.

### Performance and footprint
- C++20, Win32, **Direct2D/DirectWrite** and the Windows Shell — linked against the **static
  CRT**, so the executable has no runtime dependencies beyond Windows itself.
- Closed shutter = **no window and no measurable CPU**; the process only paints while you are
  interacting with it.
- **Icon cache** with a size limit, **lazy icon loading**, and a one-click *Clear icon cache*.
- A 39-test unit suite covers settings serialisation, the application model and the storage
  layer.

### Portable by design
- Everything lives next to the executable:

  ```
  TaskTile.exe
  Data\
   ├─ Settings\settings.json      your options (validated on load)
   ├─ Apps\apps.json              launcher entries, in order
   ├─ Backups\                    five most recent files + corrupt-* copies
   ├─ Fonts\                      optional font files you added
   ├─ Icons\                      cached icons
   └─ Logs\tasktile.log           rotating log
  ```
- **Writes are atomic**, the previous file is backed up, and a damaged `settings.json` is kept
  as `Backups\corrupt-settings-*.json` before the newest good backup is restored.
- Move or back up by copying the folder — the startup entry and the Start-menu shortcut are
  repaired to the new path on the next launch.

---

## Screenshots

| Appearance | Screens and pager |
| --- | --- |
| ![Appearance settings page](docs/images/settings-appearance.png) | ![Screens settings page](docs/images/settings-screens.png) |
| **Applications** | **Launcher behaviour** |
| ![Applications settings page](docs/images/settings-applications.png) | ![Launcher settings page](docs/images/settings-launcher.png) |

<img src="docs/images/launcher.png" width="264" align="right" alt="The shutter with six apps">

The shutter on the right is the real window at 2× — six entries, the four command buttons and
the three-bead page indicator.

<br clear="all">

---

## Download and run

Grab the latest `TaskTile-x.y.z-win64.zip` from [**Releases**](https://github.com/Mahantor/TaskTile/releases),
unzip it anywhere and run `TaskTile.exe`. Nothing is installed into Windows — delete the folder
and it is gone (remove the pinned shortcut and the Start-menu entry first if you pinned it).

### Pin it once

Windows will not let a program pin itself, so pinning is a one-time right-click:

1. Run `TaskTile.exe`. Explorer opens with `TaskTile.lnk` selected in your Start menu.
2. Right-click it → **Pin to taskbar** (on Windows 11 choose **Show more options** first if you
   only see the short menu).
3. Click the new taskbar icon. The shutter unrolls above it and stays anchored there.

The shortcut can be shown again later from **Settings → General → Pin to taskbar…**.

### Add your applications

- **Drag & drop** `.exe`, `.lnk` or `.url` files (or folders) from Explorer onto the shutter, or
- right-click the taskbar icon → **Add applications…** (works even while TaskTile is closed), or
- right-click the shutter's empty area → **Add application…**.

---

## Building from source

### Requirements

| Tool | Version |
| --- | --- |
| Visual Studio 2022 Build Tools (MSVC `cl`, toolset v143) or newer | used: 14.52 |
| Windows SDK | 10.0.19041 or newer (used: 10.0.26100) |
| CMake | 3.25+ |
| Ninja | 1.10 or newer |
| Python 3.10+ | only for regenerating the icon/font assets |

### Build and test

```bat
:: from a normal command prompt — the script locates and calls vcvars64.bat
build\scripts\build.bat release

:: run the unit tests
build\out\release\bin\TaskTileTests.exe
```

The script configures with Ninja into `build\out\release` and builds `TaskTile.exe` plus
`TaskTileTests.exe`. If Visual Studio or CMake/Ninja lives somewhere unusual, set `TT_VS_DIR`
and `TT_TOOLS` (see [`docs/Build.md`](docs/Build.md)).

Manual route from a **Developer Command Prompt** (presets are included):

```bat
cmake --preset release
cmake --build --preset release
ctest --preset release
```

Package the portable folder locally with `powershell -File build\scripts\package.ps1`.

More detail, troubleshooting and asset regeneration: [`docs/Build.md`](docs/Build.md).

### Continuous integration

[`.github/workflows/build.yml`](.github/workflows/build.yml) builds, tests and packages the
project on GitHub's Windows runners:

- every push to `main` and every pull request: configure → build → unit tests → portable zip →
  uploaded as the `TaskTile-win64` workflow artifact;
- every tag `v*`: the same, plus a **GitHub Release** with `TaskTile-<version>-win64.zip` and its
  `.sha256` checksum.

To cut a release: `git tag v1.1.0 && git push origin v1.1.0` — the workflow does the rest.

---

## Documentation

| Document | Contents |
| --- | --- |
| [`docs/UserGuide.md`](docs/UserGuide.md) | Every-day use: pinning, the shutter, adding apps, settings pages, data folder |
| [`docs/Architecture.md`](docs/Architecture.md) | Module map, windows, rendering, threading and data model |
| [`docs/Performance.md`](docs/Performance.md) | How the numbers were measured and what they are |
| [`docs/Build.md`](docs/Build.md) | Toolchain, manual build, tests, packaging, assets |

## Typeface and third-party

The interface typeface is **MiSans** (Xiaomi), Latin subsets embedded inside the executable and
loaded through DirectWrite's in-memory font loader; JSON comes from **nlohmann/json**. Details and
licences: [`THIRD-PARTY-NOTICES.md`](THIRD-PARTY-NOTICES.md). TaskTile itself is not affiliated
with or endorsed by Xiaomi or the nlohmann/json authors.

## Known limitations

- **Pinning cannot be automated.** Windows 11 ignores the `taskbarpin` verb and ignores shortcuts
  copied into the pinned folder, so the one-time right-click above is the only supported path.
- **You cannot drop files onto a taskbar button.** Dropping works on the shutter and on the
  floating tile; the jump-list *Add applications…* task covers the rest.
- The shell does not expose the rectangle of an individual taskbar button, so the shutter anchors
  to the point where you clicked. Launches that do not come from the taskbar (Start menu, jump
  list, second instance) anchor to the tray side.
- The primary monitor's taskbar is the supported configuration.
- MiSans covers Latin here; other scripts fall back to the system UI font.

## Author and licence

**TaskTile** was designed, written and is maintained by **SaeID/Rz
([@Mahantor](https://github.com/Mahantor))** — the original and canonical repository is
<https://github.com/Mahantor/TaskTile>.

Copyright © 2026 SaeID/Rz (Mahantor).

TaskTile is free software: you can redistribute it and/or modify it under the terms of the **GNU
General Public License, version 3 or (at your option) any later version** — see [`LICENSE`](LICENSE).
It is distributed in the hope that it will be useful, but **without any warranty**, without even
the implied warranty of merchantability or fitness for a particular purpose.

If you received this code under another author's name or from another repository, that copy is
not from the original author: copies and forks must keep this notice and the GPL licence, and
must credit the project. Please report such copies by opening an issue here.
