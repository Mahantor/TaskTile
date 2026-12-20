# User guide

## What you see

TaskTile is a **pinned taskbar icon**. It looks and behaves like a pinned File Explorer button:
same size, same place, and it is still there when TaskTile is not running.

## Pinning it (once)

1. Start `TaskTile.exe`. Explorer opens with `TaskTile.lnk` selected.
2. Right-click it → **Pin to taskbar** (or **Show more options** → *Pin to taskbar* on Windows 11).
3. Click the pinned icon.

Forgot the shortcut location? It is also in the Start menu under **TaskTile**, and Settings →
General → **Pin to taskbar...** reopens it.

## The shutter

Clicking the taskbar icon unrolls a panel above the taskbar, anchored to the icon. Clicking the
icon again rolls it back up, and so does a click anywhere else. `Ctrl+Alt+Space` toggles it from
the keyboard and `Ctrl+Alt+,` opens the settings window. Hovering the icon does nothing: the
button carries no title, so the shell has no tooltip or preview to show for it.

| Action | Result |
| --- | --- |
| Click a row | Launches the app (and closes the panel by default) |
| Right-click a row | Open · Open as administrator · Open file location · Rename… · Change icon… · Refresh icon · Remove from launcher |
| Right-click empty space | Add application… · Refresh icons · Settings… · Exit TaskTile |
| Drag a file onto the panel | Adds it (`*.exe`, `*.lnk`, `*.url`) |
| Drag a row | Reorders the list |
| Click the command bar | Add · Refresh · Settings · Exit (order and position are configurable) |
| Click a page bead | Switch screen (see below) |
| Arrow keys + Enter | Navigate and launch (Page Up / Page Down change screen) |
| Escape or click outside | Roll the shutter up |

Closed rows marked **missing** mean the target file is gone; you get a warning instead of a
silent removal, and **Open file location** still works where possible.

## Screens and the pager

The shutter can hold up to **nine screens**. While there is more than one, a pager with one bead
per screen floats in its own strip above the shutter, or sits inside under the command buttons
(**Screens → Beads under the buttons**). Click a bead, or press Page Up / Page Down, to switch
screens. **Screens** also holds the screen count, the bead colour, one of 16 bead designs and
"reopen on the last screen". The **Applications** page manages one screen at a time: it adds
applications and folders to the screen you pick, reorders rows by dragging, moves an entry to the
next screen with its badge and removes it with the cross.

## Adding applications

- Drag files from Explorer onto the shutter. The panel stays open while the mouse button is held,
  even though the drag starts outside it, so the file lands where you let go.
- Right-click the taskbar icon → **Add applications…** (jump-list task) — this survives even when
  TaskTile is closed, because the jump list belongs to the shortcut.
- Right-click the shutter's empty area → **Add application…**.

Shortcuts keep their own arguments and working directory because TaskTile launches the `.lnk`,
not the resolved executable. Duplicates (same target, same arguments) are rejected.

## Open as administrator

Right-click a row → **Open as administrator**. The normal UAC prompt appears. TaskTile itself
never elevates.

## Settings

Open from the jump list on the taskbar icon, or from the shutter's context menu.

While this window is open the shutter is shown as a **live preview** beside its taskbar icon and
stays there, so size, width, font, colour, bead and animation changes can be watched on the real
panel as they are made. It rolls up again when the settings window closes; nothing is drawn twice
and nothing flickers. Clicking the taskbar icon while settings is open brings the settings window
back to the front (also when it was minimised); it does not disturb the preview.

- **General** — start with Windows, start minimised, single instance, keyboard shortcut,
  floating tile, pin to taskbar, open data folder, reset everything.
- **Launcher** — close after launch, close on outside click, close on Escape, **minimum width**,
  maximum height (taller lists scroll), **item font size** and **item icon size** (up to 96 px).
  The width you set is a floor: a long name or a bigger icon widens the panel on its own so
  nothing is clipped.
- **Appearance** — System/Light/Dark; accent mode Windows / Custom colour / Two themes (one per
  theme) / Rotate; accent colour(s), **glow**, **glow intensity**, **transparency**, **corner
  radius**; **scroll bar** colour, opacity, glow and width; **interface font** (installed fonts or
  font files you added), **interface weight**, **settings text size**, **launcher font**.
- **Animation** — one of seven opening animations (Curtain, Slide, Pop, Spring, Bloom, Glide,
  Fade) and its duration; 0 disables motion.
- **Position** — automatic taskbar anchoring, anchor edge, horizontal and vertical offsets,
  floating-tile size, reposition now.
- **Performance** — icon cache, cache size, lazy icon loading, clear cache.
- **Applications** — pick a screen, then add applications or folders to it; drag rows to
  reorder, click the badge to move an entry to the next screen, click the cross to remove it.
  The **command bar** section sets the order of the four buttons by dragging the chips onto one
  another.
- **Screens** — number of screens (1–9), reopen on the last screen, whether the beads sit under
  the command buttons, bead colour and the **bead design** grid (16 designs).
- **About** — version, paths, typeface, live memory/GDI/USER counts, exit.

Changes apply immediately and are saved at once.

## Optional floating tile

If you preferred the earlier always-visible tile, enable **General → Floating tile**. The
shutter then opens against the tile instead of the click position, and the taskbar icon keeps
working too.

## Where everything lives

```
TaskTile.exe
Data\
 ├─ Settings\settings.json     your options (validated on load)
 ├─ Settings\window-state.json last taskbar edge, tile visibility
 ├─ Apps\apps.json            launcher entries, in order
 ├─ Backups\                   five most recent files + corrupt-* copies
 ├─ Fonts\                     font files you added in Appearance
 ├─ Icons\                     cached icons (limited by the Performance setting)
 └─ Logs\tasktile.log          rotating log (also records pin state and launch failures)
```

**Move**: copy the folder, run it again; shortcut and startup entry are repaired to the new
location. **Back up**: copy `Data\`. **Restore**: copy it back beside the executable.

## If the icon is not there

The shortcut lives in your Start menu (`shell:programs`); if it was deleted, TaskTile recreates
it on the next start. Windows may also unpin it after a feature update — pin it again, the
entries are untouched.

## Exit

Jump list → **Exit TaskTile**, or the button on the About page. There is intentionally no tray
icon; while the shutter is closed the process has no windows and uses no measurable CPU.
