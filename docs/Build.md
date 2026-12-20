# Building TaskTile

TaskTile is a plain CMake project with no external dependencies to fetch: JSON is vendored as a
single header in `third_party/`, the typeface subsets are checked in as `.ttf` files and embedded
as resources, and the C runtime is linked statically.

## Toolchain

| Component | Minimum | Used for the 1.0.0 build |
| --- | --- | --- |
| MSVC `cl` (toolset v143, Visual Studio 2022 Build Tools or newer) | 14.30 | 14.52 |
| Windows SDK (`rc.exe`, `mt.exe`, `WindowsApp.lib`) | 10.0.19041 | 10.0.26100 |
| CMake | 3.25 | 4.4.4 |
| Ninja | 1.10 | 1.13.2 |
| Python (asset scripts only) | 3.10 | 3.14 |

`CMakeLists.txt` refuses non-MSVC compilers, compiles as C++20 with `/W4 /permissive- /utf-8`,
and sets `CMAKE_MSVC_RUNTIME_LIBRARY` to `MultiThreaded` so no Visual C++ redistributable is
needed on the target machine.

## Build script (recommended)

```bat
build\scripts\build.bat release
```

From a normal command prompt the script:

1. finds Visual Studio (`TT_VS_DIR`, a local VS 18 Build Tools path, then `vswhere -latest`),
2. calls that installation's `vcvars64.bat` for the x64 environment,
3. configures with Ninja into `build\out\release`,
4. builds `TaskTile.exe` and `TaskTileTests.exe` in parallel.

Environment overrides:

| Variable | Meaning |
| --- | --- |
| `TT_VS_DIR` | Visual Studio / Build Tools folder that contains `VC\Auxiliary\Build\vcvars64.bat` |
| `TT_TOOLS` | folder holding `cmake.exe` and `ninja.exe` when they are not on `PATH` |

Use `build\scripts\build.bat debug` for a debug build in `build\out\debug`.

> `build\scripts\*.bat` must keep **CRLF** line endings — `cmd.exe` mis-parses labels in an
> LF-only batch file. `.gitattributes` enforces this.

## Manual build (developer prompt)

Open a **Developer Command Prompt for VS** so `cl`, `rc` and `mt` are on `PATH`, plus `cmake`
and `ninja`:

```bat
cmake --preset release
cmake --build --preset release
ctest --preset release
```

The `release` preset is Ninja + single-config + `Release`. Without presets:

```bat
cmake -S . -B build\out\release -G Ninja -DCMAKE_BUILD_TYPE=Release -DCMAKE_CXX_COMPILER=cl -DCMAKE_MT=mt
cmake --build build\out\release --parallel
```

`-DTASKTILE_BUILD_APP=OFF` builds only the core library and the tests.

## Tests

```bat
build\out\release\bin\TaskTileTests.exe
:: or
ctest --preset release
```

The suite is self-contained (no data files, temporary folders only) and covers settings
serialisation and validation, the application model (dedupe, rename, pages), panel geometry and
the storage layer (atomic writes, backups, corrupt-file recovery).

## Packaging

Local check of the portable output:

```powershell
powershell -File build\scripts\package.ps1
```

It copies `build\out\release\bin\TaskTile.exe` to `publish\Portable\`, prints its size and SHA-256
and, from a developer prompt where `dumpbin` is available, lists the DLL imports so an
unexpected dependency is visible.

## Continuous integration and releases

[`.github/workflows/build.yml`](../.github/workflows/build.yml) runs on `windows-latest` for every
push to `main`, every pull request, every tag `v*` and on manual dispatch:

| Step | What it does |
| --- | --- |
| Checkout + `ilammy/msvc-dev-cmd` | Fresh clone, x64 MSVC environment |
| Configure / Build | `cmake -S . -B build/out/release -G Ninja -DCMAKE_BUILD_TYPE=Release`, `cmake --build --parallel` |
| Unit tests | Runs `TaskTileTests.exe`, fails the job on a non-zero exit code |
| Package | `dist/TaskTile-<version>-win64.zip` with `TaskTile.exe`, both READMEs, `LICENSE`, `THIRD-PARTY-NOTICES.md`, plus a `.sha256` file |
| Upload artifact | `TaskTile-win64` (14 days) for branch and pull-request builds |
| Release (tags only) | `gh release create v<version> …` with the zip and checksum attached |

Non-tag builds label themselves `1.0.0-dev+<short sha>`.

### Cutting a release

```sh
git tag -a v1.0.0 -m "TaskTile 1.0.0"
git push origin v1.0.0
```

The same commit is built again, the zip is named `TaskTile-1.0.0-win64.zip`, the release is
created with the tag as verify-tag and notes generated from the commits since the previous tag.
The project version string lives in three places and all three are cosmetic in the package:
`project(TaskTile VERSION …)` in `CMakeLists.txt`, the About page text in
`src/ui/SettingsWindow.cpp`, and the tag itself (which is what names the zip and the release).

## Regenerating assets

```sh
python tools/make_icon.py       # resources/tasktile.ico + docs/images/icon-{256,48,16}.png
python tools/prepare_fonts.py   # resources/fonts/src/*.woff2 -> resources/fonts/MiSans-*.ttf
```

`prepare_fonts.py` needs `pip install fonttools brotli`. Both outputs are checked in, so ordinary
builds never run Python.

## What gets built

| Target | Output | Notes |
| --- | --- | --- |
| `TaskTile` | `build\out\<cfg>\bin\TaskTile.exe` | `WIN32` GUI subsystem, static CRT, embedded manifest (per-monitor DPI v2, common controls v6, `asInvoker`) |
| `TaskTileTests` | `build\out\<cfg>\bin\TaskTileTests.exe` | Console, links `tt_core` only |

## Troubleshooting

| Symptom | Cause and fix |
| --- | --- |
| `ERROR: Visual Studio with the C++ toolset was not found` | Install the "Desktop development with C++" workload or set `TT_VS_DIR`. |
| `ERROR: ninja.exe not found on PATH` | Install Ninja (or `winget install Ninja-build.Ninja`) or point `TT_TOOLS` at the folder that has it. |
| `rc.exe` / `mt.exe` not found | The Windows SDK is missing; the Visual Studio Installer adds it with the C++ workload. |
| Tests pass locally but fail in CI | Check CRLF on any batch file you edited; `git add --renormalize .` restores it. |
| Antivirus quarantines a freshly built exe | Unsigned local builds trip SmartScreen heuristics; the CI artifact is built from the same source on GitHub-hosted runners. |
