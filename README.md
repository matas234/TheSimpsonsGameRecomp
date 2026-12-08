# The Simpsons Game Recompiled (Native Renderer Fork)

This fork of [YesterMester/TheSimpsonsGameRecomp](https://github.com/YesterMester/TheSimpsonsGameRecomp)
runs *The Simpsons Game* (Xbox 360, 2007) as a native PC program. Upstream translates
the game's PowerPC code into C++ and draws through an emulated Xbox 360 GPU. This fork
adds a native RenderWare renderer on Direct3D 12 and Vulkan that you can switch to
with F5 while playing.

You need your own legally obtained Xbox 360 copy of the game (USA, Title ID
`45410809`). This repository contains no game content.

## Status

| Feature | State |
|---|---|
| Emulated GPU renderer (default) | Playable. Use it for normal play. |
| Native renderer (F5) | Experimental. Draws the world, characters, sky and clouds, far backdrop, shadows, ink outlines, some particles and HUD text, with visible differences from the original. |
| Built-in ISO installer | Works. Point it at your ISO on first launch. |
| Keyboard and mouse | Turns on when no gamepad is connected. F1 lists the bindings. |
| Frame pacing | Caps to your display's refresh rate unless you set a limit. |
| Console-accurate mode | `--original_console_mode=true` turns off every enhancement. |

## Known issues

Native renderer:

- Ink outlines match the emulator pixel for pixel on Direct3D 12. Two
  exceptions: Homer's hair lines read slightly heavier, and the far backdrop
  (overworld mountains, cooling towers, Uranus globe) gets no outlines.
- The far backdrop is static: the text on the Uranus ring doesn't spin.
- Some effects are missing: several particle systems, torch fire, light cones,
  water, and the crack lines on cave and cliff walls.
- Far buildings look slightly darker than in the original.
- *Medal of Homer* characters cast long slanted shadows instead of small blobs.
- Some HUD pieces are missing, and objective text after an inline button icon gets cut off.

General:

- A few scripted sequences break above 30 FPS (upstream
  [#2](https://github.com/YesterMester/TheSimpsonsGameRecomp/issues/2)). Switch to
  30 FPS or console-accurate mode for those.
- Videos can show a black screen on Windows with Direct3D 12. Set `gpu = "vulkan"`.
- The Direct3D 11 backend, the Android build and the family ragdoll test are
  experimental.

## Roadmap

1. Close the remaining visual gaps in the native renderer (list above).
2. Recheck every level against emulated with the parity tools (`CLAUDE.md` has
   the last sweep).
3. macOS on Apple Silicon.
4. Remaining campaign bugs and upstream work: widescreen HUD and movies, audio
   underruns, Android.

## Quick start

1. Build the `simpsons` target (see below).
2. Run `simpsons.exe` (or `./simpsons` on Linux). It finds an `extracted/` folder
   next to it or in a parent folder. If it finds none, a setup wizard asks for your
   ISO and extracts it.
3. Plug in a gamepad, or play with keyboard and mouse.

| Key | Action |
|---|---|
| F1 | Keyboard and mouse controls |
| F2 | Debug menu |
| F3 | Performance overlay |
| F4 | Settings overlay |
| F5 | Switch between native and emulated rendering |
| F6 / F8 | Free camera / photo mode |
| `` ` `` | Console log |
| Home | Capture a GPU trace of one frame |

Settings live in `simpsons.toml` next to the executable. Command-line flags override
it. Saves go to `%LOCALAPPDATA%\simpsons` on Windows and
`~/.local/share/simpsons` on Linux.

## Building

You build the game and the ReXGlue SDK together with CMake.

Windows needs LLVM/Clang 20, Visual Studio Build Tools (C++ workload), CMake 3.25+,
Ninja and Python 3:

```powershell
git clone https://github.com/matas234/TheSimpsonsGameRecomp.git
cd TheSimpsonsGameRecomp\simpsons
cmake --preset win-amd64-relwithdebinfo `
      -DREXSDK_DIR="$PWD/../tools/rexglue-sdk" `
      "-DCMAKE_C_FLAGS=-march=x86-64-v3" "-DCMAKE_CXX_FLAGS=-march=x86-64-v3"
cmake --build --preset win-amd64-relwithdebinfo --target simpsons
```

Linux needs Clang 20, CMake 3.25+, Ninja, pkg-config and the GTK 3, Vulkan, X11/XCB,
Wayland, xkbcommon, udev, ALSA, PulseAudio, PipeWire and D-Bus development packages
(`.github/workflows/build.yml` lists them):

```sh
git clone https://github.com/matas234/TheSimpsonsGameRecomp.git
cd TheSimpsonsGameRecomp/simpsons
cmake --preset linux-amd64-relwithdebinfo \
      -DREXSDK_DIR="$PWD/../tools/rexglue-sdk" \
      "-DCMAKE_C_FLAGS=-march=x86-64-v3" "-DCMAKE_CXX_FLAGS=-march=x86-64-v3"
cmake --build --preset linux-amd64-relwithdebinfo --target simpsons
```

Git does not track `simpsons/generated/default/`. Generate it from your own
`default.xex` with ReXGlue and XenonRecomp.

## Testing

```powershell
python tools/bench/recomp_gates.py --build simpsons/out/build/win-amd64-relwithdebinfo --require-generated --check-xex
.\tools\rexglue-sdk\out\win-amd64\unit_tests.exe "[cvar],[filesystem],[graphics],[shutdown]"
python tools/bench/native_parity_bench.py --exe simpsons/out/build/win-amd64-relwithdebinfo/simpsons.exe --game-data extracted --xenos-parity
```

The first runs the accuracy gates, the second the SDK unit tests, and the third
compares native and emulated frames. Contributors: `CLAUDE.md` holds the technical
notes on the renderer and the game's graphics.

## Layout

```text
simpsons/            Game hooks and the native renderer (src/native/)
simpsons/re/         Reverse-engineering notes
tools/rexglue-sdk/   ReXGlue runtime, GPU backends, unit tests
tools/XenonRecomp/   PowerPC to C++ recompiler
tools/bench/         Accuracy gates and parity tools
launcher/, modkit/   Launcher and modding kit (from upstream)
android/             Android preview (from upstream)
```

## Legal

*The Simpsons Game* is © 2007 Electronic Arts Inc. *The Simpsons* and its characters
belong to their owners. Xbox and Xbox 360 are trademarks of Microsoft Corporation.

This unofficial, non-commercial fan project has no affiliation with Electronic Arts,
Fox, Microsoft or any other rights holder. The repository holds no textures, models,
audio, video, scripts or level data; the game runs only on data you extract from your
own copy. Please don't ask for or share game files in issues. The software comes
without warranty.

## License

The project's own code is under the [GNU General Public License v3.0](LICENSE). The
ReXGlue SDK (`tools/rexglue-sdk`) uses the BSD 3-Clause License, derived from Xenia.
XenonRecomp (`tools/XenonRecomp`) uses the MIT License. Third-party libraries keep
their own licenses (`tools/rexglue-sdk/thirdparty`).

## Credits

- [YesterMester](https://github.com/YesterMester/TheSimpsonsGameRecomp): creator of
  the upstream recompilation.
- [Xenia](https://xenia.jp): the emulator research behind the ReXGlue runtime.
- Tom Clay: author of the ReXGlue SDK.
- [XenonRecomp](https://github.com/hedge-dev/XenonRecomp) by hedge-dev and contributors.
- [mchughalex/skate3recomp](https://github.com/mchughalex/skate3recomp): inspiration
  for the native RHI, ISO installer and frame pacing.
- Upstream contributors frankyfife, tronuo / tronuo0, Gabry179, awemancba,
  anasalialamgir, and everyone who reported bugs and tested builds.
- Libraries: SDL3, Dear ImGui, glslang, SPIRV-Tools, FFmpeg, spdlog, fmt, toml++ and
  Tracy.
