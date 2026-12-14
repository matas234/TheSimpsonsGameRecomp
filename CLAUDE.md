# CLAUDE.md

Working notes for this repository. Keep this file concise and current: update it
in the same commit as any change that alters a workflow, command, or rule here,
and record deep engine/shader findings in `docs/native-renderer-notes.md`.

## What this is

A fork of `YesterMester/TheSimpsonsGameRecomp`: a static recompilation of
*The Simpsons Game* (Xbox 360, title `45410809`) into C++ on the ReXGlue runtime
(Xenia-derived). This fork adds a native renderer for the game's RenderWare 3.7
engine (`SimpsonsNativeRenderer`) on a thin D3D12/Vulkan RHI (`nrhi`), toggled
live with `F5`. The default renderer is the emulated Xenos GPU.

Hard rules:

- `--original_console_mode=true` must remain a strict no-op for every
  enhancement (`ConsoleAccurateMode()`).
- Verify claims in old comments/docs against the running game or microcode
  before building on them.
- Edit `simpsons/src/native/shaders/native_shaders.h` (HLSL and GLSL together).
  `simpsons_*.hlsl` and `generated_shaders_spirv.h` are unused legacy files.
- Keep `sizeof(CapturedDrawItem)` stable unless intentionally invalidating
  recorded `.snap` files in `tests/ssim/`.
- Commit only when asked. Commit messages: short subject, plain body, no
  attribution lines.

## Layout

```text
simpsons/src/                 Hand-written hooks (REX_FUNC overrides)
simpsons/src/native/          Native renderer: scene_capture.*, simpsons_native_renderer.*,
                              texture_cache.*, particle_shader.*, shaders/native_shaders.h
simpsons/generated/           Recompiled game code (untracked)
tools/rexglue-sdk/            Runtime, GPU backends, nrhi, unit tests
tools/native-renderer/        Hand-ported Xenos shaders (native_shaders/*.frag) & trace tools
tools/bench/                  recomp_gates.py, native_parity_bench.py, ssim_suite.py
docs/                         native-renderer-notes.md, ssim-testing.md, native-particles.md
simpsons/re/                  Upstream RE notes (native_renderer_plan.md, etc.)
extracted/                    Game data (local, untracked)
tests/ssim/                   Local snapshots, locations.toml, baselines, shots (untracked)
```

## Build & verify (Windows)

```sh
# 1. Build simpsons.exe
cd simpsons && cmake --build out/build/win-amd64-relwithdebinfo --target simpsons

# 2. Static & accuracy gates (compile flags, defect ratchets, XEX check)
python tools/bench/recomp_gates.py --build simpsons/out/build/win-amd64-relwithdebinfo \
    --require-generated --check-xex

# 3. SDK unit tests (filtered set: 667 assertions / 43 test cases pass)
./tools/rexglue-sdk/out/win-amd64/unit_tests.exe "[cvar],[filesystem],[graphics],[shutdown]"
```

- **SDK DLL caveat:** The build does not copy `rexruntimerd.dll` next to
  `simpsons.exe`. After changing anything under `tools/rexglue-sdk/`, copy
  `tools/rexglue-sdk/out/win-amd64/rexruntimerd.dll` into
  `simpsons/out/build/win-amd64-relwithdebinfo/`.
- **Unit tests:** The unfiltered suite has 25 pre-existing failures (heap,
  codegen, PM4 queries); always run the filtered set above.

## Testing modes

### 1. Parity bench (`tools/bench/native_parity_bench.py`)

Runs 5 automated cases across D3D12 and Vulkan (`16:9 4x MSAA`, `21:9 ultrawide`,
and `--original_console_mode=true`) and checks clean init, non-black output,
D3D12/Vulkan parity, and fast shutdown:

```sh
python tools/bench/native_parity_bench.py \
    --exe simpsons/out/build/win-amd64-relwithdebinfo/simpsons.exe --game-data extracted
```

Optional flags:

- `--live-3d`: also captures live 3D gameplay on D3D12 and Vulkan and checks
  cross-backend RGB/SSIM parity (`--level <ID>`, `--render-scale <f>`,
  `--dwell <sec>`).
- `--xenos-parity`: also captures emulated Xenos and scores D3D12/Vulkan SSIM
  against emulated (`frame_delay=520`; use `frame_delay=900` in Python API for
  matching Land of Chocolate camera).
- Notes: delete old `*_shot_0.ppm` before rerunning `run_emulated_xenos_3d_case`
  into the same folder; pass absolute log paths. Harness windows are unfocused;
  focus-dependent bugs need `SetForegroundWindow` after an Alt keypress.

### 2. Deterministic SSIM suite (`tools/bench/ssim_suite.py`)

Compares native vs emulated (and vs saved baselines) on the exact same frozen
frame using saved snapshots + camera poses (full details in
`docs/ssim-testing.md`):

```sh
# Record a new location in-game (F6 free cam, F11 record, F8 unfreeze)
python tools/bench/ssim_suite.py record LAND_OF_CHOCOLATE

# Run all or selected locations
python tools/bench/ssim_suite.py run
python tools/bench/ssim_suite.py run --location LAND_OF_CHOCOLATE_1 --location SPR_HUB_4
python tools/bench/ssim_suite.py run --level SPR_HUB --update-baseline
python tools/bench/ssim_suite.py run --location SPR_HUB_4 --game-arg=--gpu=vulkan

# Run a raw test script file
python tools/bench/ssim_suite.py script LAND_OF_CHOCOLATE my_script.txt
```

- Current verified scores (D3D12, 4× MSAA): `LAND_OF_CHOCOLATE_1` `0.9777` vs
  emulated (`1.0000` vs baseline), `SPR_HUB_3` `0.9545`, `SPR_HUB_4` `0.9649`.
  `SPR_HUB_1` and `SPR_HUB_2` predate static-command-buffer snapshot storage
  and need re-recording.
- Caveats: one snapshot load per launch; ~1 in 3 snapshot loads stalls or drops
  scenery (rerun the location; `--update-baseline` rejects shots `< 0.8` vs
  emulated). Snapshots must be recorded and run with the same boot path
  (`--quick_launch_fast_title=true`). The harness uses a Windows job object so
  aborted runs do not leave `simpsons.exe` locking the binary.

### 3. Interactive hotkeys & CLI flags

- **In-game hotkeys:** `F5` toggle native/emulated, `F6` free camera, `F8` photo
  mode freeze/unfreeze, `F9` teleport family to camera (cheats on), `F11` record
  SSIM location.
- **Native renderer CVARs:** `--native_guest_renderer=true`,
  `--gpu=d3d12|vulkan`, `--native_render_msaa=1|2|4|8`,
  `--native_render_scale=<f>`, `--native_render_shadows=true|false`,
  `--native_render_overlay_2d=true|false`, `--native_render_test_scene=true`,
  `--native_render_debug_view=0|1|2` (`0` final, `1` edge buffer, `2` ink mask),
  `--native_render_ultrawide_aspect=<f>`, `--native_capture_frame_path=<bmp>`,
  `--native_capture_frame_delay=<N>`.
- **Quick launch & scripting:** `--quick_launch_level=<ID>` (IDs in
  `simpsons/src/debug_menu.cpp`), `--quick_launch_fast_title=true` (~6 s to
  level vs 21 s; off by default because `native_parity_bench` timing depends on
  boot time), `--test_script_file=<path>`, `--test_location_dir=<dir>`.
- **GPU inspection & validation:**
  - `--dump_shaders=<dir>` writes Xenos microcode (`*.ucode.frag/.vert`) and
    translated shader dumps.
  - `--readback_resolve=fast` keeps emulated resolves (including the G-buffer)
    readable in guest memory.
  - `--draw_telemetry=true` logs draws (excludes static command buffer replays).
  - Vulkan sync validation (SDK `C:\VulkanSDK\1.4.363.0`): set
    `VK_INSTANCE_LAYERS=VK_LAYER_KHRONOS_validation` and
    `VK_KHRONOS_VALIDATION_VALIDATE_SYNC=true`.

## Native renderer architecture

- **Capture (game thread):** Hooks on EA mesh scopes (`sub_826FF4C8` world,
  `sub_82701220`, `sub_82700318` skinned, `sub_82701448`, `sub_82701638`),
  shadow casters (`sub_82706378`), `DrawIndexedVertices` (`sub_8244D360`), and
  `DrawVertices` (`sub_8244CF78`) append into `g_accumulating`.
- **Static command buffers:** Sky and static scenery are recorded once at load
  (`sub_826F4D08`..`sub_826F4F58`) and appended on `D3DDevice_RunCommandBuffer`
  (`sub_8245C7A0`), refreshing live constants (`c40` ink ID, `c22.x` clock).
- **Publish:** `PublishCapturedScene()` runs on `D3DDevice_Swap`
  (`sub_824544F0`) on the recording thread (not the swap callback
  `sub_82453EB0`, which runs on another thread and caused flicker).
- **Render (render thread):** `ConsumeCapturedScene()` runs Pass 0 (2:1 2048²
  shadow atlas), Pass 1 (opaque + blended/particle layers, HDR color + edge
  buffer, MSAA edge pick), Pass 2 (ink composite + 2D HUD overlays), and the
  final PWL gamma ramp pass.
- **Pause behavior:** Native yields to emulated while paused (pause menu),
  except during photo mode (`FreecamWorldFrozen`).

## Debugging workflows

- **Inspect shader microcode:** launch with `--dump_shaders=<dir>` (or pass
  `--game-arg=--dump_shaders=<dir>` to `ssim_suite.py`).
- **Per-draw emulated state / bisecting:** add a temporary `fprintf` or early
  return by shader hash in `D3D12CommandProcessor::IssueDraw` (`REXLOG_*` from
  that path can be dropped). Resolved targets live on GPU unless
  `--readback_resolve=fast` is set.
- **Guest-side hooks:** any temporary `REX_FUNC(sub_X)` needs
  `REX_EXTERN(sub_X);` before it so it links against the recompiled symbol.
- **Find which native draw covers a pixel:** temporarily hash draw index into
  `base_color` (white texture) and dump draw metadata, or use
  `--native_render_debug_view=1` / `2`.
- **Return to a spot interactively:** debug menu Teleport page ("Save position"
  / "Go to saved position" with `--cheats=true`).

## Further documentation

- `docs/native-renderer-notes.md` — verified RW 3.7.0.2 / XDK addresses,
  G-buffer shader table, shading/ink/shadow/material details, and open work.
- `docs/ssim-testing.md` — deterministic SSIM suite & test script reference.
- `docs/native-particles.md` — particle vertex/pixel shader notes and status.
- `simpsons/re/native_renderer_plan.md` — upstream native renderer plan.
