# Performance

All numbers below were measured on the development machine (Windows 11 x64, 1920x1080 at
100% DPI, 12 logical cores) with the Release build
(`build\out\release\bin\TaskTile.exe`, 1,633,280 bytes) running from `publish\Portable`.

## Method

- Memory: `Get-Process` (`PrivateMemorySize64`, `WorkingSet64`, `PeakWorkingSet64`).
- GDI/USER objects: `GetGuiResources` on the process handle.
- CPU: delta of `TotalProcessorTime` over the sample window, divided by wall time and core
  count (so 0.002% means two thousandths of one percent of total machine capacity).
- Reproducible: sample `Get-Process` (working set, CPU) and `GetGuiResources` (GDI, USER)
  for the `TaskTile` process over 60 s while idle.

## Results

| Scenario | Private bytes | Working set | CPU | GDI | USER | Threads | Handles |
| --- | --- | --- | --- | --- | --- | --- | --- |
| Fresh start, no menu opened (45 s) | 53.2 MB | 49.0 MB | 0.002% | 11 | 11 | 9 | 379 |
| Menu opened (8 entries, icons cached) (40 s) | 59.8 MB | 58.8 MB | 0.000% | 60 | 19 | 10 | 492 |
| After 30 menu open/close cycles (12 s) | 60.9 MB | 60.2 MB | 0.000% | 60 | 18 | 10 | — |

The third row is the stability check: ten cycles took private bytes from 59.8 to 60.9 MB, and
twenty more cycles left it at exactly 60.9 MB with GDI/USER counts unchanged. Memory settles
once the icon set has been extracted and does not grow with use.

### Taskbar mode (floating tile disabled — the default)

| Scenario | Private bytes | Working set | CPU | GDI | USER | Threads | Handles |
| --- | --- | --- | --- | --- | --- | --- | --- |
| Shutter open (40 s) | 58.4 MB | 55.7 MB | 0.005% | 50 | 17 | 11 | 474 |
| Shutter closed, after the one-time shell load (40 s) | 63.1 MB | 75.9 MB | 0.005% | 54 | 20 | 12 | 774 |
| After 8 more open/close cycles | 63.0 MB | 76.0 MB | — | — | — | 12 | 774 |

Taskbar mode costs more than the tile-only mode because creating the shortcut, reading the pinned
folder and building the jump list pull the shell's own icon/jump-list machinery into the process
(shell32, propsys, the in-memory font of the shell's command handlers). It is a one-time load:
handles went 474 → 774 once and then stayed at 774 across eight further cycles, with GDI/USER
counts flat, so it is a plateau rather than a leak.

Startup to a visible, painted tile is under a second on this machine (measured by the time
between process start and the tile's window appearing in a window enumeration poll).

Application-level behaviour:

- **Idle CPU is effectively zero.** There is no timer while idle: hover animation runs only
  between hover states, the launcher animates for ~160 ms, and nothing polls. The measured
  0.002–0.003% is the message loop waking for Windows' own notifications.
- **Resource growth is bounded.** The icon pixel cache is an LRU limited by
  `maxIconCacheSize` (default 128); the Direct2D bitmap cache in the launcher is cleared when
  the icon size or theme changes; `ID2D1TextFormat` instances are cached by
  (size, weight, alignment) and never grow with the number of entries.
- **No GDI/USER leaks observed** across 30 menu open/close cycles: 60 GDI / 18 USER objects
  with the menu used and closed, 11/11 on a fresh start. The settings window adds its own
  render target while it is open and releases it on destroy.

## Targets versus reality

The engineering targets were private ≤ 20 MB idle, working set ≤ 35 MB idle, and CPU < 0.1%.
CPU meets its target with a wide margin. Memory does not, and the reasons are known:

| Component | Approximate contribution | Why it is there |
| --- | --- | --- |
| Direct2D + DirectWrite + their workers | ~20–25 MB private, 3 extra threads | per-pixel-alpha rounded surfaces, anti-aliased geometry, real text shaping |
| Shell icon extraction (`IShellItemImageFactory`) | ~8–12 MB once the menu has been used | original icons for shortcuts and packaged apps |
| Embedded MiSans faces (3 subsets) | ~1–2 MB | the requested UI typeface without installing it |
| Application heap, DIB surfaces, caches | ~6–8 MB | window buffers and the bounded caches |

The honest trade-off: the previous GDI-only variant was smaller, but the layered
Direct2D path is what makes the tile and menu look like Windows 11 (rounded translucent
surfaces, soft glow, correct text) without a compositor tree or a swap chain. Dropping
Direct2D would mean hand-rolled alpha text rendering with worse quality at every DPI.

If a 20 MB private-byte budget is a hard requirement, the realistic plan is a separate
"minimal" renderer: GDI + a 32bpp DIB for the tile only, with Direct2D loaded lazily the first
time the menu opens. That would keep the idle footprint near 25–30 MB and leave the current
look whenever the menu is in use. It is a substantial change to `LayerSurface` and is recorded
here as the known path rather than claimed as done.

## What was measured, and what was not

- Measured: idle memory/CPU, menu-open memory/CPU, 30 menu open/close cycles, GDI/USER counts,
  thread and handle counts, startup latency, binary size, unit-test suite (all
  passing), and the settings pages read back with Windows OCR to prove no label is clipped.
- Verified by hand on this machine: `--show` forwards to a running instance (single PID), `--quit`
  ends it, the shutter anchors on the click position when it comes from the taskbar and falls
  back to the tray side otherwise, Escape and outside-click both roll it up, and Windows 11
  ignores the `taskbarpin` verb (so pinning stays a user action). The shutter's end state and
  position were captured and read back with OCR; the intermediate unroll frames were not
  captured frame-by-frame, because screen capture latency is the same order as the animation.
- Not measured: an eight-hour soak, 1,000 open/close cycles, 100 application launches, and
  multi-DPI sweeps (125/150/175/200%). The code paths exist (bounded caches, no timers,
  per-monitor v2 scaling) but they have not been exercised long enough to be reported as
  passing). The same sampling method makes a re-measurement comparable.
