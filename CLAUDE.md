# CLAUDE.md

This file provides guidance to Claude Code (claude.ai/code) when working with code in this repository.

## Project Overview

Alchemy Viewer is a third-party client for Second Life, forked from the official Linden Lab viewer. It is a large C++ desktop application (~750 source files in the main viewer module alone) using OpenGL for rendering, with builds targeting Windows, macOS, and Linux.

## Build System

CMake with vcpkg for dependency management. The source root for CMake is `indra/` (not the repo root). CMake presets are generated: `indra/CMakePresets.json` includes one file per generator under `indra/cmake/presets/`, written by `indra/cmake/presets/generate.py` from its tables — edit the script and rerun it, not the JSON.

### Prerequisites

- CMake 4.0+, Visual Studio 2026 (Windows; MSVC 14.50 or newer, enforced by `cmake/MSVCVersion.cmake` and `llpreprocessor.h`) or Xcode (macOS) or GCC/Clang+Ninja (Linux)
- Rust 1.89+ (rustup) for pnj2k, the JPEG 2000 codec of every build (`AL_USE_PNJ2K`; `-DAL_USE_OPENJPEG=ON` takes OpenJPEG instead), and for the Velopack update client (`AL_USE_VELOPACK`), whose C APIs Corrosion builds from `indra/rust`
- The .NET SDK (`dotnet tool restore`) only for Velopack installers, and on Linux `squashfs-tools` for the AppImage
- Python 3 with `llsd` (`pip install -r requirements.txt`) only for the four tests that spawn a Python peer; without it they are registered disabled
- Python 3 with `PyYAML` and `llsd`, plus bison 3 and flex (on macOS Homebrew's: `brew install bison flex`), only for LL's LSL compiler (`indra/lscript`, a test-only reference); without them it is left out

CMake files are formatted with gersemi (`.gersemirc` at the repo root): run `gersemi -i <files>` on any CMake file you edit.

### Configure (first time or after CMake changes)

```
# Windows (Visual Studio 2026)
cmake -S indra --preset vs2026-os

# Linux (Ninja)
cmake -S indra --preset ninja-os

# macOS (Xcode)
cmake -S indra --preset xcode-os
```

Append `-os` presets for open-source builds, omit `-os` for proprietary builds (adds `-DAL_ENABLE_PROPRIETARY=ON`). List available presets: `cmake -S indra --list-presets`

### Build

```
# Windows
cmake --build build-Windows-vs2026-os --config Release

# Linux
cmake --build --preset ninja-os-release

# macOS
cmake --build build-Darwin-xcode-os --config Release
```

Configuration types: `Debug`, `OptDebug` (debug build, release libs), `RelWithDebInfo` (default), `Release`.

The viewer executable lands at `build-<OS>-<preset>/newview/<CONFIG>/` (e.g., `SecondLifeViewer.exe` on Windows, `SecondLife.app` on macOS).

### Tests

Tests are off by default. To enable: add `-DAL_BUILD_TESTS=ON` to the configure command. Then run via CTest:

```
ctest --test-dir build-<OS>-<preset> --output-on-failure -LE manual
```

`-LE manual` leaves out the benchmarks and the pending one-process runs of Catch2 binaries (label `combined_pending`), as the build's own test target does. `-L <library>` runs one library's tests, and `-R '^<binary>/<file stem>$'` one file's.

Tests are Catch2 v3 and live alongside the library they test in `indra/<library>/tests/` directories. A library's test files build into one binary with `al_add_test_binary` (`indra/cmake/ALAddTestBinary.cmake`), on the harness in `indra/test/`, each file still a CTest entry of its own. Run one file by hand as `<binary> "[#<file stem>]~[.]"`, and add `--order rand` to shuffle. Benchmarks are files of the same binaries (`BENCH_SOURCES`), run by `ctest -L benchmark -V`. How to write a test, and the rules a test binary needs, are in `doc/TESTING.md`. Integration tests are in `indra/integration_tests/`.

## Architecture

### Source Tree (`indra/`)

All source code lives under `indra/`. The codebase is organized as a set of libraries that the main viewer application (`newview`) links against. Dependency flows downward — libraries only depend on libraries listed above them:


### Architecture breakdown
- @doc/ARCHITECTURE.md