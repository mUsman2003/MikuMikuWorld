# Dependencies Report

## Summary
- **Current Version**: `5.1.0.0` (C++20)
- **License**: GNU AGPL-3.0-or-later (preserving original MIT license notices in `Licenses/`)
- **Bundled / Vendored Libraries (`Depends/`)**: 10 (Dear ImGui, GLFW, GLAD, DirectXMath, miniaudio, stb_image, stb_vorbis, nlohmann/json, cpp-httplib, zlib)
- **CMake `FetchContent` Dependencies**: 6 (GLFW, portable-file-dialogs, libogg, libopus, opusfile, Brotli)
- **Optional External Runtime Tool**: 1 (FFmpeg CLI for Game Preview MP4 video export)
- **Platform SDKs**: Windows 10/11 SDK (Win32 / COM `IFileDialog` / GDI / OpenGL / Version), macOS Frameworks (Cocoa / OpenGL), Linux (X11 / OpenGL / ALSA / D-Bus)
- **Runtime Font Assets**: 2 (FontAwesome 5 Solid, Noto Sans CJK)
- **Build Tools**: CMake 3.20+, Visual Studio 2022 / MSBuild (Windows), Xcode CLT (macOS), GCC/Clang (Linux), optional Ruby (`Rakefile`), NSIS, 7-Zip

---

## Dependency Table

| Library / Tool | Version | Purpose | Used In | Platform | How Included |
| :--- | :--- | :--- | :--- | :--- | :--- |
| **Dear ImGui** | v1.92.5 | Immediate-mode GUI framework (with GLFW, OpenGL3, `imgui_stdlib`, and multi-viewport backends) | `ImGuiManager.cpp`, `ScoreEditorWindows.cpp`, `ScoreEditorTimeline.cpp`, `ScorePreviewWindow.cpp`, `UI.cpp` | Cross-platform | Vendored source files under `Depends/ImGui`, compiled directly into the target. |
| **GLFW** | 3.4 | Window creation, OpenGL context management, input & drag-and-drop callbacks | `main.cpp`, `Application.cpp`, `OpenGlLoader.cpp` | Cross-platform | Fetched via CMake `FetchContent` (`3.4`); precompiled `glfw3.lib` under `Depends/GLFW` for MSBuild. |
| **GLAD** | 0.1.36 | OpenGL 4.6 Core (+ S3TC extension) function loader | `OpenGlLoader.cpp`, `Rendering/`, `ScorePreviewWindow.cpp` | Cross-platform | Vendored source (`Depends/glad/src/glad.c`), compiled directly into the target. |
| **DirectXMath** | 3.20b | SIMD vector/matrix math for 2D orthographic rendering and quad transformations | `Rendering/Camera.cpp`, `Rendering/Quad.cpp`, `Rendering/Renderer.cpp`, `Rendering/VertexBuffer.cpp`, `ScorePreviewWindow.cpp` | Cross-platform | Vendored header-only library under `Depends/DirectXMath`. |
| **miniaudio** | v0.11.23 | Real-time audio engine, playback speed resampling, and WAV/MP3/FLAC PCM decoding | `Audio/Sound.cpp`, `Audio/Sound.h`, `Audio/AudioManager.cpp`, `ScorePreviewWindow.cpp` | Cross-platform | Vendored single-header library under `Depends/miniaudio` (`MINIAUDIO_IMPLEMENTATION` in `Audio/Sound.cpp`). |
| **stb_image** | v2.30 | Image loading (PNG, JPEG, BMP, etc.) for textures, skins, preview backgrounds, and intro cover art | `Rendering/Texture.cpp`, `OpenGlLoader.cpp`, `ScorePreviewWindow.cpp` | Cross-platform | Vendored header-only library under `Depends/stb_image`. |
| **stb_vorbis** | v1.22 | Ogg Vorbis audio decoding | `Audio/Sound.cpp`, `Audio/Sound.h` | Cross-platform | Vendored source (`Depends/stb_vorbis/stb_vorbis.c`, compiled as C++ on MSVC). |
| **libogg** | v1.3.5 | Ogg bitstream framing required by `opusfile` | Linked by `opusfile` | Cross-platform | Fetched & built statically via CMake `FetchContent` (`build/_deps/ogg-*`). |
| **libopus** | v1.5.2 | Opus audio codec decoder | Linked by `opusfile` | Cross-platform | Fetched & built statically via CMake `FetchContent` (`build/_deps/opus-*`). |
| **opusfile** | `master` | High-level `.opus` audio stream decoding (48 kHz PCM) | `Audio/Sound.cpp` | Cross-platform | Fetched & built statically via CMake `FetchContent` (`build/_deps/opusfile-*`). |
| **Brotli** *(MIT License)* | v1.1.0 | Decompresses the downloaded ML tempo detection model bundle (`staged-17-f16.rten.onnx.bundle.br`) — `https://github.com/google/brotli` | `TempoDetect/TempoDetectAssets.cpp` | Cross-platform | Fetched & built statically via CMake `FetchContent` (`brotlidec`). License notice in `Licenses/Brotli-MIT.txt`. |
| **Next SEKAI Editor Tempo Detection** *(GNU AGPL-3.0-or-later)* | `main` | ML tempo/beat/downbeat detection frontend, OpenGL 3.3 Core inference shaders, reader v2 decoder, and timing model-assist logic (`Copyright (C) 2026 Kyle Chang`, `https://github.com/qwewqa/next-sekai-editor-experiments`) | `TempoDetect/*.h`, `TempoDetect/*.cpp` | Cross-platform | Ported directly into `MikuMikuWorld/TempoDetect/`; model weights auto-downloaded/cached at runtime. Notice in `Licenses/NextSekaiTempoDetect-AGPL-3.0-or-later.txt`. |
| **JSON for Modern C++ (`nlohmann/json`)** | 3.12.0 | Chart serialization/deserialization, configuration (`config.json`), and presets | `Score.cpp`, `ApplicationConfiguration.cpp`, `JsonIO.cpp`, `NotesPreset.cpp` | Cross-platform | Vendored header-only library under `Depends/json`. |
| **cpp-httplib** | 0.30.1 | Gzip compression/decompression helpers for `.gz` chart files | `Score.cpp` | Cross-platform | Git submodule under `Depends/cpp-httplib`. |
| **zlib** | 1.3.2 | Deflate/gzip compression backend for chart `.gz` files | Linked by `cpp-httplib` / `Score.cpp` | Cross-platform | System `ZLIB` on macOS/Linux; precompiled `Depends/zlib/lib/zlibstatic.lib` fallback on Windows. |
| **portable-file-dialogs** | `main` | Cross-platform native open/save file dialogs (used on macOS/Linux; Win32 COM `IFileDialog` STA thread used on Windows) | `File.cpp` | Cross-platform | Fetched header-only via CMake `FetchContent` (`build/_deps/portable-file-dialogs-src`). |
| **FFmpeg** *(Runtime, Optional)* | 7.x+ | External CLI encoder piped from `ScorePreviewWindow` for MP4 video export (H.264 / H.265, AAC, video backgrounds with `scale`, `crop`, `fps`, `setpts`, `boxblur`, `drawbox`, `tpad`, `fade`, `overlay`, `vflip`) | `ScorePreviewWindow.cpp` (`findFFmpegExecutable`, `startVideoExport`) | Cross-platform | Not compiled into the binary; discovered next to the executable (`ffmpeg.exe`) or on system `PATH`. |
| **Windows SDK / Win32 API** | Windows 10/11 SDK | Window subclassing, drag-and-drop, COM `IFileDialog` on dedicated STA thread, `CreateProcessW` FFmpeg piping, Win32 GDI intro slide text baking (`CreateDIBSection`/`DrawTextW`), version metadata, locale detection | `main.cpp`, `Application.cpp`, `File.cpp`, `IO.cpp`, `Utilities.cpp`, `ScorePreviewWindow.cpp` | Windows-only | System headers (`<Windows.h>`, `<shobjidl.h>`) & system libraries (`opengl32.lib`, `Version.lib`, `gdi32.lib`, `ole32.lib`). |
| **FontAwesome (Solid)** | 5.x | UI icons for toolbar, controls, copy history pin/unpin, layer delete, and preview transport | `ImGuiManager.cpp`, `IconsFontAwesome5.h` | Cross-platform | Runtime font asset at `res/fonts/fa-solid-900.ttf`. |
| **Noto Sans CJK** | Noto CJK | Fallback font supporting English, Japanese, Korean, Chinese, Russian, Vietnamese, and Turkish glyphs | `ImGuiManager.cpp` | Cross-platform | Runtime font asset at `res/fonts/NotoSansCJK-Regular.ttc`. |

---

## Build System Architecture

1. **CMake (`CMakeLists.txt`) — Cross-Platform Primary Build**
   - Requires **CMake 3.20+** and **C++20**.
   - Automatically fetches `glfw` (`3.4`), `portable-file-dialogs` (`main`), `ogg` (`v1.3.5`), `opus` (`v1.5.2`), `opusfile` (`master`), and `brotli` (`v1.1.0`) via `FetchContent`.
   - Builds a native `.app` bundle on macOS (`Contents/Resources/res/`), a GUI executable without a console window on Windows (`/SUBSYSTEM:WINDOWS /ENTRY:mainCRTStartup`), and a standard binary on Linux.
   - Automatically copies `MikuMikuWorld/res/` and `readme.html` next to the built executable (or into the macOS bundle).

2. **Visual Studio 2022 / MSBuild (`MikuMikuWorld.sln` / `MikuMikuWorld.vcxproj`) — Windows Native Build**
   - Compiles with MSVC C++20 (`/std:c++20`, x64 Release/Debug).
   - Links precompiled `Depends/GLFW/lib/glfw3.lib`, `Depends/zlib/lib/zlibstatic.lib`, and CMake-built `build/_deps/{ogg,opus,opusfile}-build/Release/*.lib`.
   - Post-build event copies `res\`, `readme.html`, `MikuMikuWorld.exe`, and `ffmpeg.exe` (when present) into `x64\Release\` and `..\MMW4A_v4.3.1_Output\`.

3. **Packaging Automation (`Rakefile`)**
   - Optional Ruby Rake tasks for MSBuild compilation, NSIS installer packaging (`installerBase.nsi`), 7-Zip archiving, and i18n CSV translation coverage checks.

---

## Platform-Specific Code & Portability Status

### Portability Status: **Cross-Platform (Windows, macOS, Linux)**

All core editing, audio playback (MP3/WAV/FLAC/OGG/Opus), OpenGL rendering, and Game Preview features compile and run across Windows, macOS, and Linux via `CMakeLists.txt`. Remaining `#ifdef _WIN32` blocks are isolated with cross-platform fallbacks:

1. **Native File Dialogs (`File.cpp`)**:
   - **Windows**: Runs modern COM `IFileDialog` on a dedicated STA thread (avoids UI/OpenGL deadlocks) with per-category remembered folders (Charts, Music, Backgrounds, Video Export).
   - **macOS / Linux**: Uses `portable-file-dialogs`.
2. **Process Piping for Video Export (`ScorePreviewWindow.cpp`)**:
   - **Windows**: Uses `CreatePipe` + `CreateProcessW` (`CREATE_NO_WINDOW`) with stderr logged to a temp file.
   - **macOS / Linux**: Uses `popen` / `pclose`.
3. **Pure OpenGL Intro Slide Text Baking (`ScorePreviewWindow.cpp`)**:
   - **Windows**: Uses Win32 GDI (`CreateDIBSection` + `CreateFontW` + `DrawTextW` with `Segoe UI` Unicode fallback) to rasterize intro text once per export into RGBA OpenGL textures (zero Dear ImGui font atlas overhead).
   - **macOS / Linux**: Compiles cleanly with a safe stub fallback (geometric slide & cover art still render via pure OpenGL).
4. **Window & System Integration (`main.cpp`, `Application.cpp`, `IO.cpp`, `Utilities.cpp`)**:
   - **Windows**: Win32 `WndProc` subclassing (`WM_DROPFILES`, `WM_TIMER` live resize), `MessageBoxExW`, `GetFileVersionInfoW`, `GetUserDefaultLocaleName`.
   - **macOS / Linux**: Standard GLFW callbacks, compile-time `MMW_VERSION` macro, and portable UTF-8 / locale handling.
