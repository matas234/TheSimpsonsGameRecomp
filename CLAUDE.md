# CLAUDE.md

Working notes for this repository. Keep this file current: update it in the same
commit as any change that alters a fact recorded here, and add new verified
findings as you make them. Mark anything not yet verified as such.

## What this is

A fork of YesterMester/TheSimpsonsGameRecomp: a static recompilation of
*The Simpsons Game* (Xbox 360, title `45410809`) into C++ on the ReXGlue runtime
(Xenia-derived). The fork adds a native RenderWare 4.5 renderer
(`SimpsonsNativeRenderer`) on a thin D3D12/Vulkan RHI (`nrhi`), toggled live with
F5. The default renderer is the emulated Xenos GPU ("Emulated").

Rules that hold everywhere:

- `--original_console_mode=true` must stay a strict no-op for every enhancement.
  Native capture checks `ConsoleAccurateMode()`; keep doing that.
- Earlier work by a weaker model left unverified claims in code comments and docs.
  Verify against the running game before building on any of them.
- Commit only when asked. Commit messages: short subject, plain body, no
  attribution lines.

## Layout

```text
simpsons/src/              Hand-written hooks (REX_FUNC overrides of recompiled functions)
simpsons/src/native/       Native renderer: scene_capture.*, simpsons_native_renderer.cpp,
                           shaders/native_shaders.h (HLSL + GLSL, the ones actually used)
simpsons/generated/        Recompiled game code (untracked)
simpsons/re/               Reverse-engineering notes (native_renderer_plan.md has the XDK map)
tools/rexglue-sdk/         Runtime, GPU backends, nrhi, unit tests
tools/native-renderer/     Hand-ported Xenos shaders (native_shaders/*.frag) and trace tools
tools/bench/               recomp_gates.py, native_parity_bench.py
extracted/                 Game data (local, untracked)
```

`simpsons/src/native/shaders/simpsons_*.hlsl` and `generated_shaders_spirv.h` are
stale inputs/outputs of `tools/shaderkit/compile_native_shaders.py`; the game does
not use them. Edit `native_shaders.h`, and change HLSL and GLSL together.

## Build and verify (Windows)

```sh
cd simpsons && cmake --build out/build/win-amd64-relwithdebinfo --target simpsons
python tools/bench/recomp_gates.py --build simpsons/out/build/win-amd64-relwithdebinfo \
    --require-generated --check-xex
./tools/rexglue-sdk/out/win-amd64/unit_tests.exe "[cvar],[filesystem],[graphics],[shutdown]"
python tools/bench/native_parity_bench.py \
    --exe simpsons/out/build/win-amd64-relwithdebinfo/simpsons.exe --game-data extracted
```

- The full unit test suite has 25 pre-existing failures (heap, codegen, PM4
  queries). Run the filtered set above; it passes (667 assertions).
- The parity bench prints `"passed": true` per mode; 6 is the current baseline.
- Visual checks: `native_parity_bench.run_live_3d_case(..., frame_delay=900)` and
  `run_emulated_xenos_3d_case(...)` capture the same *Land of Chocolate* camera;
  compare with `compute_image_parity` (SSIM). The default `frame_delay=70` gives a
  different camera. Current SSIM native vs emulated: about 0.83.
- Harness runs are unfocused. Focus-dependent bugs need the game window forced to
  the foreground (`SetForegroundWindow` after an Alt key press).
- Vulkan sync validation: Vulkan SDK at `C:\VulkanSDK\1.4.363.0`; set
  `VK_INSTANCE_LAYERS=VK_LAYER_KHRONOS_validation` and
  `VK_KHRONOS_VALIDATION_VALIDATE_SYNC=true`.

## Native renderer: how it works

- The game thread records draws into `g_accumulating` from hooks on the EA mesh
  scopes (`sub_826FF4C8` world, `sub_82701220`, `sub_82700318` skinned,
  `sub_82701448`, `sub_82701638`) and `DrawIndexedVertices` (`sub_8244D360`).
- `PublishCapturedScene()` runs at `D3DDevice_Swap` (`sub_824544F0`), on the
  recording thread. Publishing from the swap callback `sub_82453EB0` (another
  thread) split frames and caused the focused-window flicker.
- Static command buffers: the game records the sky and static scenery once at load
  (`sub_826F4D08` begin, `sub_82701448` draws, `sub_826F4F58` end) and replays them
  each frame with `D3DDevice_RunCommandBuffer` (`sub_8245C7A0`). Native stores each
  buffer's draws and appends them on replay (once per buffer per frame).
- The render thread takes the published scene (`ConsumeCapturedScene`) and draws:
  shadow map, scene (color + normal/id edge buffer), ink composite, 2D overlay.

## Verified facts about the game's rendering

XDK addresses (from `simpsons/re/native_renderer_plan.md`, confirmed in use):
`D3DDevice_Clear 82453C30`, `Resolve 82455570`, `Swap 824544F0`,
`DrawIndexedVertices 8244D360`, `DrawVertices 8244CF78`, `SetTexture 824408E0`,
`SetPixelShader 82445278`, `RunCommandBuffer 8245C7A0`. The hook named
`RecordClearColor` sits on `sub_824529C0`, which is not Clear. All gameplay clears
are black; the sky is a mesh.

Device state (device pointer is `r3` of the draw calls):

- Constant shadows: vertex `device + 0x780`, pixel `device + 0x1780`, 16 bytes per
  register. They hold the values for the draw being issued.
- Bound shader objects: pixel `device + 12684`, vertex `device + 12688`.
- `sub_8245EC68(device, dirty_mask, first_register, shadow)` uploads constants in
  groups of four registers, mask bit 63 = group 0; `first_register` 0x4000 = VS,
  0x4400 = PS.
- Shader hash = `XXH3_64bits` over the guest microcode bytes (as the SDK names them).

Shading pipeline (Land of Chocolate):

- World pixel shaders write a packed G-buffer; the full-screen composite
  `346B23B40037EB24` (once per frame) builds the final color. It also reads an
  outline buffer (`6116B6CC7219148B` edge search, `380049563CA2AB0A` blur) and a
  lookup texture on `tf2` indexed by packed material data. The final color tracks
  the texture's RGB (blue is preserved), so it is not a pure (R,G) palette.
- Cel lighting: lit when `N·L > 0.125` (`c253.w`) and outside cast shadow,
  otherwise × 0.7 (`c252.x`). Gamma space, no tone mapping, no ambient or rim.
- Light direction: pixel constant `c36`, world space, one value per level
  (`(0.663, 0.643, 0.383)` here). Native reads it from `sub_8245EC68` uploads.
- Only characters cast shadows. Static world casts none.
- Sampler roles in world shaders: `tf2` base texture at `uv0`, `tf0`/`tf1` shadow
  maps (3×3 PCF), `tf3` second texture (detail or normal map).
- Detail layer (`E170B95B0BC27F3C`, the main world shader): factor
  `1 + sign(d) * saturate(|d| * c46.rgb)` with `d = detail - c45.rgb`, times
  `c49.w`, applied to the base color. Coordinates `uv0 * c47.xy`, or world position
  projected along the dominant vertex normal (z wins, then y, else x → `(y, z)`)
  when VS `c46.w > 0.5`. The EA block parameters `0xC0852CFE`, `0x72EAB412`,
  `0x73EAB412` equal `c47`, `c46`, `c45`; `c49.w` comes from the pixel constant
  shadow at draw time.
- Ground (`E1C255A88844EA9B`): tangent-space normal map on `tf3`, its own light
  vector `c44` (`(5, -300, -250)` for the plaza), banded N·L
  (`c46.y * (c45.w + c45.w * facing)`), toon specular `pow(R·V, c50.x)` masked by
  base alpha × `c47.x`, cut below `c46.z`, scaled by `c46.w`. Its output goes
  through the composite's lookup texture, so a direct port does not match yet.
- Ink outlines: edge search `6116B6CC7219148B` reads the G-buffer (`tf0`; `.z` and
  `.w` hold flags at 0.46 and 0.6, `.x` an id, `.y` a depth-like value) at eight
  ±0.5 px offsets (`c20`-`c27` × `c50.x`). With point sampling the −0.5 offsets
  land on the pixel itself, so only the right, lower and lower-right neighbours
  count and the line sits on one side of a boundary. Native compares the same
  three neighbours. The composite then dilates `tf1` over a 1 px cross, scales by
  `c20.x` (140), thresholds at `c22.x` (0.1) and darkens the color by
  `1 - 0.75 * tf0` (`c50.x * c253.x`); that part is not ported (unverified
  reading of the disassembly).
- Emulated also draws ink at material boundaries inside one mesh (pink window
  frames against the wall); native's edge ids are per draw, so it misses those.

## Debugging techniques that work

- `--dump_shaders=<dir>` writes microcode disassembly (`*.ucode.frag/.vert`).
- Per-draw GPU state: add a temporary block in `D3D12CommandProcessor::IssueDraw`
  (it sees all draws). Write to a file with `fprintf`; `REXLOG_*` lines from that
  path get dropped.
- Guest-side checks: temporary `REX_FUNC` overrides calling `__imp__sub_X`, and
  env-var gated skips to bisect which function draws something.
- Draw telemetry: `--draw_telemetry=true`.
- In bash heredocs on Windows, `"\n"` inside Python replacement strings can turn
  into real newlines in C++ sources; check the result before building.

## Open work (most useful first)

1. Decode composite `346B23B40037EB24` and its `tf2` lookup texture; needed for the
   bump-mapped ground and probably other materials.
2. Ink at material boundaries inside a mesh (see the ink notes above).
3. Character self-shadowing and ground blob shadow.
4. Shop glass translucency (an EA shader constant, not `RpMaterial` alpha).
5. APT/Flash 2D HUD pieces (checklist icon, glow) and truncated objective text
   after inline button icons (`sub_826BE8C0`).
6. 3D particles and billboards.
7. Confirm the 0.125 / 0.7 constants in other levels.
