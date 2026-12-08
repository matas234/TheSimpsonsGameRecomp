# The Simpsons Game Recompiled (Experimental Native-Renderer Fork)

> **Fork Notice:** This repository (`matas234/TheSimpsonsGameRecomp`) is an active experimental fork of [YesterMester/TheSimpsonsGameRecomp](https://github.com/YesterMester/TheSimpsonsGameRecomp), a static recompilation of *The Simpsons Game* (Xbox 360, 2007) built on the ReXGlue runtime and XenonRecomp.

**This project does not include any game content or copyrighted assets. You must provide your own legally obtained Xbox 360 ISO of *The Simpsons Game* (USA, Title ID `45410809`).**

## Contents

- [What This Fork Aims to Be](#what-this-fork-aims-to-be)
- [Current Status](#current-status)
- [Known Issues](#known-issues)
  - [Why Native Still Looks Different from Non-Native (Not a Settings Issue)](#why-native-still-looks-different-from-non-native-not-a-settings-issue)
- [What Needs to Be Done (Roadmap)](#what-needs-to-be-done-roadmap)
- [Quick Start & Controls](#quick-start--controls)
- [Building from Source](#building-from-source)
- [Verification & Parity Tooling](#verification--parity-tooling)
- [Project Layout](#project-layout)
- [Legal](#legal)
- [License](#license)
- [Credits](#credits)

---

## What This Fork Aims to Be

Upstream [YesterMester/TheSimpsonsGameRecomp](https://github.com/YesterMester/TheSimpsonsGameRecomp) already makes the game playable on Linux, Steam Deck, Windows, and Android (preview) by translating the Xbox 360 PowerPC executable into native C++ and running graphics through the Xenia-derived Emulated Xenos GPU layer.

This fork aims to elevate the project into a **zero-dependency, modern native PC/macOS recompilation** with two strict pillars:

1. **Console-Accurate Foundation (`--original_console_mode=true`):**
   - Zero live `REX_FATAL` / `HAND PATCH` hacks, clean shutdown without deadlocks, atomic VFS save writes, high PPC opcode coverage, and automated visual/accuracy regression gates against both in-process **Emulated Xenos** and upstream **Xenia Canary**.
   - Every visual, framerate, and quality-of-life enhancement must be a **strict no-op** when `--original_console_mode=true` is enabled.
2. **Modern Native PC Experience & Native RenderWare 4.5 Renderer:**
   - **Zero-dependency standalone executable:** built-in C++/ImGui XDVDFS ISO installer wizard (no external launcher or `extract-xiso` required), automatic `extracted/` discovery, `recomplauncher.json` integration, and plug-and-play PC Keyboard & Mouse auto-enable when no gamepad is connected.
   - **Auto-VRR frame pacing:** automatic refresh-rate-aware frame cap (`AutoFrameCapHz`) alongside 30/60/high-FPS gameplay pacing.
   - **Thin D3D12 & Vulkan Native RHI (`rex::graphics::nrhi`) with live `F5` toggling:** switch seamlessly at runtime between the Emulated Xenos renderer and a data-driven **RenderWare 4.5 Native Renderer** featuring EA `0xEA2F` texture untiling, GPU character skinning, reversed-Z depth, 2048px PCF directional shadows, native MSAA (`1x`–`8x`), internal resolution scaling (`0.5x`–`3.0x`), true arbitrary-aspect ultrawide with 16:9 HUD safe-zone, crisp ink outlines, and native 2D HUD rendering.

---

## Current Status

| Mode / Feature | Status | Notes |
|---|---|---|
| **Emulated Xenos Renderer** (default, `native_guest_renderer = false`) | **Playable / Recommended** | Looks great on both Vulkan and Direct3D 12, supports up to 4× resolution scaling, no flickering. |
| **Native RW4.5 Renderer** (opt-in via `F5` or in-game menu) | **Experimental / WIP** | Renders live 3D worlds, skinned characters, EA textures, shadows, ink outlines, and RW4.5 font overlays (`~0.64` SSIM vs Emulated Xenos; `0.99+` D3D12↔Vulkan parity), but still has visual gaps vs Emulated (see [Known Issues](#known-issues)). |
| **Built-in ISO Installer & Auto-Discovery** | **Implemented** | Native C++/ImGui XDVDFS ISO extractor + automatic `extracted/` lookup when launching `simpsons.exe` directly. |
| **PC Keyboard & Mouse (`mnk_mode`)** | **Implemented** | Auto-enables on desktop PC when no gamepad is connected (respecting explicit CLI/TOML overrides); `F1` displays bindings. |
| **Auto-VRR Frame Pacing** | **Implemented** | Queries host display refresh rate and sets `AutoFrameCapHz` automatically unless overridden or in `original_console_mode`. |
| **Accuracy Foundation & CI Gates** | **Implemented** | 0 live `REX_FATAL`, 0 `HAND PATCH`, atomic save writes, clean `WM_CLOSE` shutdown, Catch2 SDK unit tests, and automated `recomp_gates.py` + `native_parity_bench.py`. |

### What Is Already Implemented in This Fork

- **Accuracy & Stability Foundation:** Eliminated live `REX_FATAL` / `HAND PATCH` code paths, fixed shutdown deadlocks, implemented atomic VFS save writes, fixed CLI > `simpsons.toml` CVar precedence (`IsFlagConfigured`), and enforced clean-checkout CI gates.
- **Standalone PC Onboarding:** Built-in C++/ImGui XDVDFS ISO setup wizard, automatic `extracted/` folder discovery up from the executable directory, `recomplauncher.json` descriptor, and automatic PC `mnk_mode` activation when no gamepad is connected.
- **Native RHI (`rex::graphics::nrhi`) + Live `F5` Toggle:** Thin D3D12 and Vulkan native rendering backends hooked into `IssueSwap`, with an in-game `Options → Recomp settings → Native renderer` UI and live `F5` toggle.
- **RenderWare 4.5 Native Scene Renderer (v1–v2 foundation):**
  - Live RW4.5 world, camera, sky clear, and character capture (`sub_826FF4C8`, `sub_82701220`, `sub_82700318`, `sub_82701448`, `sub_82701638`, `sub_824529C0`, `sub_82453EB0`).
  - EA `0xEA2F` Xenos tiled texture untiler & GPU texture cache.
  - GPU character skinning (`sub_826FE7C8` bone palettes).
  - Reversed-Z depth buffer, 2048px PCF directional shadow map, back-to-front alpha sorting, ink-outline composite pass, native MSAA (`1x`–`8x`), host-resolution-aware internal scaling (`0.5x`–`3.0x`), and RenderWare frustum widening for ultrawide.
  - Pass 3 native 2D RW4.5 Font/Canvas overlay (`sub_826BE8C0` / `sub_82401AF0`) with 16:9 ultrawide centering and pause-menu yield.
  - Automated D3D12 vs. Vulkan vs. Emulated Xenos SSIM/PSNR/MAE parity harness (`tools/bench/native_parity_bench.py --xenos-parity`).

---

## Known Issues

### Active Fork / Native Renderer Issues

1. **Native Renderer Flickering When Window Is Focused (RESOLVED):**
   - Scene objects popped in and out on Vulkan while the window was focused.
   - Cause: the captured scene was published from the swap callback (`sub_82453EB0`), which runs on a different thread than the one recording the frame's draws, so frames were cut mid-recording and lost a chunk of their meshes. Thread scheduling (changed by focus and backend) decided how often that happened.
   - Fix: publish from `D3DDevice_Swap` (`sub_824544F0`) on the recording thread. Vulkan synchronization validation was clean before and after; the bug was in the captured data, not GPU sync.

2. **Why Native Still Looks Different from Non-Native (Not a Settings Issue):**

   Even when stationary/unfocused (without flickering), the Native Renderer currently achieves `~0.78` SSIM against the Emulated Xenos renderer in *Land of Chocolate* because **4 core RenderWare 4.5 / EA visual passes have not been implemented yet**:

   1. **Multi-texture / detail layers** — the graham-cracker panels, wall sprinkles, and chocolate plaza tiles use a secondary texture/UV channel in EA's RW4.5 shader blocks that the native pass doesn't sample yet.
   2. **Sky & static scenery (now captured)** — the sky and other static objects are recorded once at load into D3D command buffers (`sub_826F4D08` → `sub_82701448` → `sub_826F4F58`) and replayed every frame with `D3DDevice_RunCommandBuffer` (`sub_8245C7A0`). Native now stores each buffer's draws and appends them on replay. The sky matches Emulated within a few levels (`(249,146,170)` vs `(249,152,175)`).
   3. **Shoppe glass opacity** — Ye Olde Chocolate Shoppe's glass stores its translucency in an EA shader float constant rather than `RpMaterial` alpha, so it currently draws opaque cyan over the chocolates inside.
   4. **APT/Flash 2D HUD** — `[RMB]` renders via RW4.5 font canvas, while Homer's head / green burp cloud / meter bar come from the separate APT/Flash 2D pass (`823F4C00`).
   5. **Shading (now matched)** — the game's world pixel shaders write a G-buffer and a full-screen composite (`346B23B40037EB24`) applies it: a pixel is lit when `N·L > 0.125` (`c253.w`) and outside cast shadow, and is otherwise scaled by `0.7` (`c252.x`), all in gamma space with no tone mapping. Native now does the same instead of hemisphere ambient + rim + ACES. The light direction is the world shaders' `c36`, read live from the pixel constant upload (`sub_8245EC68`); in *Land of Chocolate* it is `(0.663, 0.643, 0.383)`. Only characters cast shadows. The threshold and `0.7` are fixed values taken from this level's constants. Homer's self-shadowing, his ground blob shadow, ink line weight and the light plaza cobblestones still differ.

3. **Truncated 2D Objective Prompts in Native Mode:**
   - Multi-flush RW4.5 font strings containing inline button icons (e.g., `"press [View] to bring up your To Do List."`) currently drop text emitted after the inline icon in `sub_826BE8C0`.

### General / Upstream Known Issues

- **Scripted sequences above 30 FPS:** Some campaign scripts were authored for 30 FPS and can misbehave at 60+ FPS (e.g. *Lisa the Tree Hugger*, upstream [#2](https://github.com/YesterMester/TheSimpsonsGameRecomp/issues/2)). Switch to 30 FPS or `--original_console_mode=true` if a scripted sequence breaks.
- **Black screen on videos (Windows):** Switch the graphics backend to `vulkan` in settings (`gpu = "vulkan"`).
- **Direct3D 11 renderer:** Experimental; primarily tested via Proton on Steam Deck rather than native Windows drivers.
- **Audio queue under heavy CPU load:** The minimum 4-frame audio queue can still underrun under heavy CPU contention.
- **Full widescreen on Emulated Xenos:** Disabling letterboxing without the native renderer stretches the image; HUD/movie framing for arbitrary aspect ratios is still in progress.
- **Android ARM64 preview:** Requires a 4 KB memory-page kernel; sustained phone performance, audio, and suspend/resume still need qualification.
- **Native family ragdoll test:** Experimental opt-in debug tool; can freeze if the other family member contacts the fallen body.

---

## What Needs to Be Done (Roadmap)

### P0 — Stability & Correctness
- [x] **Root-cause and eliminate Native Renderer focused-window flickering:** scene publish moved onto the draw-recording thread (`D3DDevice_Swap`).
- [ ] **Keep `--original_console_mode=true` strictly isolated:** Verify every new pass and option remains a 100% no-op in console-accurate mode.

### P1 — Native Renderer Visual Parity (`~0.78` → `0.90+` SSIM vs Emulated Xenos & Xenia Canary)
- [ ] **Multi-texture / detail layers:** Inspect EA RW4.5 shader blocks (`CaptureEaShaderBlockTexture`) and secondary vertex UVs (`TEXCOORD1` / blend weights) so building sprinkles, graham-cracker panels, and plaza chocolate tiles render accurately.
- [x] **Sky & static scenery:** capture draws recorded into static command buffers and append them when the game replays them.
- [x] **Shading & tone match:** flat gamma-space cel shading with the game's `N·L` threshold and `0.7` shadow factor; ACES, ambient and rim removed; only characters cast shadows.
- [ ] **Character shadows:** match Homer's self-shadowing and ground blob shadow, and ink line weight.
- [ ] **EA shader constant alpha / glass translucency:** Parse shader float opacity parameters from EA shader blocks so Shoppe windows (`SALE 50% OFF`) and other translucent materials blend properly in Pass 1B.
- [ ] **APT/Flash 2D HUD pass & 2D text fix:** Capture the APT/Flash 2D pass (`823F4C00` via `8244CF78`) for Homer's burp meter, health donut, objective cloud backing, and checklist icons, and fix multi-flush font capture in `sub_826BE8C0` so inline-icon objective strings aren't truncated.
- [ ] **3D particles & billboards:** Capture and render `sub_82751E38` / `82751E7C` particle/billboard draws in Pass 1B.
- [ ] **Per-level light constants:** the light direction is live (`c36`); confirm whether the `0.125` threshold and `0.7` shadow factor change in other levels and read them live if they do.
- [ ] **Native VP6 movie pass:** Route fullscreen FMV cutscenes cleanly through the native RHI presentation path.
- [ ] **Optional modern post-FX (strictly off in `original_console_mode`):** Optional SSAO, subtle bloom, and extended draw distance.

### P2 — Automated Testing, Platforms & Campaign Polish
- [ ] **Multi-episode parity & Xenia Canary harness:** Expand `tools/bench/native_parity_bench.py` beyond *Land of Chocolate* (`SPR_HUB` and additional episodes) with optional upstream Xenia Canary reference comparison.
- [ ] **macOS Apple Silicon (ARM64 + MoltenVK):** Add CMake preset, MoltenVK setup, and macOS CI build checks.
- [ ] **Native audio decoupling & underrun elimination:** Decouple host audio scheduling further to eliminate underruns under load.
- [ ] **Remaining campaign & community bug fixes:** Finish verifying and fixing remaining campaign/high-FPS issues across all episodes (upstream `#2`, `#50`, `#51`, `#55`).
- [ ] **Upstream carryover work:** Complete widescreen HUD/movies, full controller artwork, Android qualification (including 16 KB page-size support), and the desktop Modkit release gate.

---

## Quick Start & Controls

1. Build `simpsons` (see [Building from Source](#building-from-source)).
2. Double-click `simpsons.exe` (or run `./simpsons` on Linux):
   - If a verified `extracted/` (or `assets/`) folder already exists next to the executable or in a parent directory, it is auto-discovered immediately.
   - Otherwise, the built-in **First-Time Game Data Setup** wizard opens so you can select your Xbox 360 ISO and extract directly into `extracted/`.
3. **Keyboard & Mouse** automatically enables on PC if no gamepad is connected (or set `mnk_mode = true` in `simpsons.toml`).

### Useful Shortcuts

| Key | Action |
|---|---|
| `F1` | Show Keyboard & Mouse controls overlay |
| `F2` | Toggle in-game Debug Menu |
| `F3` | Toggle performance / debug overlay |
| `F4` | Toggle ReXGlue settings overlay |
| `F5` | Live-toggle **Native Renderer ↔ Emulated Xenos** (experimental) |
| `F6` / `F8` | Free camera / Photo mode |
| `` ` `` (Backtick) | Toggle console log overlay |
| `Home` | Capture single-frame GPU trace |

Saves and shader caches are stored in `%LOCALAPPDATA%\simpsons` on Windows and `~/.local/share/simpsons` on Linux. Configuration lives in `simpsons.toml` next to the executable (CLI flags always take precedence over `simpsons.toml`).

---

## Building from Source

The game and ReXGlue SDK build together in one CMake project.

### Windows

Requirements: LLVM/Clang 20, Visual Studio Build Tools ("Desktop development with C++" workload), CMake 3.25+, Ninja, and Python 3.

```powershell
git clone https://github.com/matas234/TheSimpsonsGameRecomp.git
cd TheSimpsonsGameRecomp\simpsons
cmake --preset win-amd64-relwithdebinfo `
      -DREXSDK_DIR="$PWD/../tools/rexglue-sdk" `
      "-DCMAKE_C_FLAGS=-march=x86-64-v3" "-DCMAKE_CXX_FLAGS=-march=x86-64-v3"
cmake --build --preset win-amd64-relwithdebinfo --target simpsons
```

### Linux

Requirements: Clang 20, CMake 3.25+, Ninja, pkg-config, and development packages for GTK 3, Vulkan, X11/XCB, Wayland, xkbcommon, udev, ALSA, PulseAudio, PipeWire, and D-Bus (see `.github/workflows/build.yml`).

```sh
git clone https://github.com/matas234/TheSimpsonsGameRecomp.git
cd TheSimpsonsGameRecomp/simpsons
cmake --preset linux-amd64-relwithdebinfo \
      -DREXSDK_DIR="$PWD/../tools/rexglue-sdk" \
      "-DCMAKE_C_FLAGS=-march=x86-64-v3" "-DCMAKE_CXX_FLAGS=-march=x86-64-v3"
cmake --build --preset linux-amd64-relwithdebinfo --target simpsons
```

*(Note: `simpsons/generated/default/` is not committed to git; you can generate it locally from your own `default.xex` with ReXGlue/XenonRecomp. Clean-checkout CI validates the runtime, hooks, and tests without generated code.)*

---

## Verification & Parity Tooling

- **T0 Accuracy Gates:**
  ```powershell
  python tools/bench/recomp_gates.py --build simpsons/out/build/win-amd64-relwithdebinfo --require-generated --check-xex
  ```
- **SDK Catch2 Unit Tests:**
  ```powershell
  cmake --build simpsons/out/build/win-amd64-relwithdebinfo --target unit_tests
  .\tools\rexglue-sdk\out\win-amd64\unit_tests.exe "[cvar],[filesystem],[graphics],[shutdown]"
  ```
- **Live Native RHI & Emulated Xenos SSIM Parity Benchmark (Windows):**
  ```powershell
  python tools/bench/native_parity_bench.py `
      --exe simpsons/out/build/win-amd64-relwithdebinfo/simpsons.exe `
      --game-data extracted --xenos-parity --render-scale 1.0
  ```

---

## Project Layout

```text
simpsons/            Game project: hand-written hooks & native RW4.5 renderer (src/native/), recompiled output (generated/, untracked)
simpsons/re/         Reverse-engineering notes and native GPU progress snapshots
tools/rexglue-sdk/   ReXGlue runtime: kernel, audio, input, Vulkan/D3D12/D3D11 + nrhi native RHI, Catch2 unit tests
tools/XenonRecomp/   PowerPC to C++ static recompiler
tools/bench/         Accuracy gates, live 3D/Xenos SSIM parity harness, and unattended test runners
launcher/            Desktop launcher and Modkit UI (inherited from upstream)
modkit/              Modkit C++/Lua SDK, templates, tests, and docs (inherited from upstream)
android/             ARM64 Android preview app (inherited from upstream)
recomplauncher.json  Standalone launcher metadata descriptor
.github/workflows/   Build check CI on push/PR
```

---

## Legal

*The Simpsons Game* is © 2007 Electronic Arts Inc. *The Simpsons* and all related characters and trademarks belong to their respective owners. Xbox and Xbox 360 are trademarks of Microsoft Corporation.

This is an unofficial, non-commercial fan project. It is not affiliated with, endorsed by, or sponsored by Electronic Arts, Fox, Microsoft, or any other rights holder.

This repository contains **no game assets**: no textures, models, audio, video, scripts, or level data. The game runs only with data extracted from your own legally obtained Xbox 360 copy. Do not request or share copyrighted game files in issues or discussions. This software is provided as is, without warranty of any kind.

---

## License

The project's own code (hand-written game hooks, native renderer, launcher, and tooling) is licensed under the [GNU General Public License v3.0](LICENSE). The ReXGlue SDK in `tools/rexglue-sdk` is under the BSD 3-Clause License (derived from Xenia). XenonRecomp in `tools/XenonRecomp` is under the MIT License. Third-party libraries keep their own licenses; see `tools/rexglue-sdk/thirdparty`.

---

## Credits

- **[YesterMester](https://github.com/YesterMester/TheSimpsonsGameRecomp)** — creator and maintainer of the upstream *The Simpsons Game* static recompilation that this fork is built upon.
- **[Xenia](https://xenia.jp)** — the Xbox 360 emulator research project whose architecture powers the ReXGlue runtime.
- **Tom Clay** — author of the ReXGlue SDK.
- **[XenonRecomp](https://github.com/hedge-dev/XenonRecomp)** by hedge-dev and contributors.
- **[mchughalex/skate3recomp](https://github.com/mchughalex/skate3recomp)** — architectural inspiration for the native RHI, zero-dependency ISO installer, and Auto-VRR product bar.
- **Upstream contributors:** frankyfife, tronuo / tronuo0, Gabry179, awemancba, anasalialamgir, and everyone who reported bugs and tested builds.
- **Third-party libraries:** SDL3, Dear ImGui, glslang, SPIRV-Tools, FFmpeg, spdlog, fmt, toml++, and Tracy.
