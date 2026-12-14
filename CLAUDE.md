# CLAUDE.md

Working notes for this repository. Keep this file current: update it in the same
commit as any change that alters a fact recorded here, and add new verified
findings as you make them. Mark anything not yet verified as such.

## What this is

A fork of YesterMester/TheSimpsonsGameRecomp: a static recompilation of
*The Simpsons Game* (Xbox 360, title `45410809`) into C++ on the ReXGlue runtime
(Xenia-derived). The fork adds a native renderer for the game's RenderWare 3.7 engine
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
  different camera. Current SSIM native vs emulated: about 0.964.
- Deterministic SSIM at chosen spots: `tools/bench/ssim_suite.py` (see
  `docs/ssim-testing.md`). A location is a snapshot plus a camera pose, recorded
  in game with F11; `run` loads it under the photo mode's pause and captures
  native and emulated from the same frame, and compares native with a baseline
  (identical across launches). One launch per location: a second snapshot load
  in one launch hangs on the audio pause. Locations and shots live in the
  untracked `tests/ssim/`. Snapshots only work under the boot path they were
  recorded with (see the doc). Before a shot the script runs `settle 3`: it
  waits until the game has opened, read or written no file for 3 s, ignoring
  `audiostreams` (music and dialogue stream all the time; the hub never went
  quiet with them). The game runs in a Windows job that kills it when the
  harness exits, and a run that reports no progress for 120 s is abandoned; a
  leftover `simpsons.exe` used to block the next build's link. About one
  snapshot load in three still hangs or drops the level's scenery in both
  renderers (cause not found); `--update-baseline` skips shots below 0.8
  against emulated so such a run never becomes the reference.
  A snapshot also stores native's static command buffer draws: a restore
  brings back the game's buffers from the session that saved it, which native
  never saw recorded, so before this native drew no level scenery after a load
  (SPR_HUB_2: river only, 0.56). Snapshots saved before this change load
  without that data and need recording again. LAND_OF_CHOCOLATE_1: 0.978
  against emulated. SPR_HUB_3 (hub street car park): 0.956. SPR_HUB_1 and
  SPR_HUB_2 predate the change.
- Quick launch boot: the title screen (front-end state 6, `0x82D08C98`) takes
  no press until its intro has played, about 11.5 s; nothing loads meanwhile.
  `--quick_launch_fast_title` runs the UI clock (`sub_827C0F78`) 16x until
  state 7, and the level runs about 6 s after launch instead of 21. Off by
  default, since the parity bench's `frame_delay` camera depends on boot time.
- The native renderer yields to emulated while the game clock is paused (pause
  menu), except in the photo mode (`FreecamWorldFrozen`); before that, native
  shots taken in photo mode were emulated frames.
- The build does not copy `rexruntimerd.dll` next to `simpsons.exe`. After changing
  anything under `tools/rexglue-sdk`, copy
  `tools/rexglue-sdk/out/win-amd64/rexruntimerd.dll` into the build folder, or the
  game runs the old runtime.
- `run_emulated_xenos_3d_case` stops as soon as its `*_shot_0.ppm` exists; delete
  old shots before rerunning into the same folder. Its log paths are relative to
  the repo root (the game's working directory), so pass absolute paths.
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

Engine version: RenderWare 3.7.0.2, not 4.x. Model clumps in the decoded `.str`
streams carry the chunk stamp `0x1C02002D` (3.7.0.2, build 45). On top of the
standard skin (`0x116`), HAnim (`0x11E`) and material effects (`0x120`) plugins
they use EA plugins `0xEA13`, `0xEA15`, `0xEA16`, `0xEA2E` and `0xEA33`, which
the PC 3.7 SDK does not contain. No model uses the SDK's toon plugin (`0x12E`).

XDK addresses (from `simpsons/re/native_renderer_plan.md`, confirmed in use):
`D3DDevice_Clear 82453C30`, `Resolve 82455570`, `Swap 824544F0`,
`DrawIndexedVertices 8244D360`, `DrawVertices 8244CF78`, `SetTexture 824408E0`,
`SetPixelShader 82445278`, `SetIndices 8243C768`, `SetPredication 82467450`,
`RunCommandBuffer 8245C7A0`. The hook named `RecordClearColor` sits on
`sub_824529C0`, which is not Clear. All gameplay clears are black; the sky is a
mesh.

RenderWare 3.7.0.2 addresses & globals (verified against `rwsrc-v3.7.0.2`):
`RwD3D9SetStreamSource 823EEBD8`, `RwD3D9SetTransform 823EF028`,
`_rwD3D9CameraBeginUpdate 823F00C0`, `RwCameraSetViewWindow 823F1C98`,
`RwFrameUpdateObjects 823F2460`, `RwFrameGetLTM 823F2540`,
`RwMatrixInvert 823F3DC8`, `RwD3D9DrawIndexedPrimitive 823F49D0` (calls
`DrawIndexedVertices` with `lr = 0x823F4A78`), `RwD3D9DrawPrimitive 823F4B60`
(`lr = 0x823F4C00`), `RwD3D9DynamicVertexBufferLock 823FC848`,
`_rwD3D9RenderStateFlushCache 82400040`, `RwD3D9SetRenderState 82400170`,
`RwD3D9SetTextureStageState 824001E0`, `RwD3D9SetTexture 82401AF0`,
`rxD3D9Im2DRenderFlush 82408CC0`, `_rwD3D9Im2DRenderLine 82408EB0`,
`_rwD3D9Im2DRenderTriangle 824090A8`, `_rwD3D9Im2DRenderPrimitive 82409308`,
`_rwD3D9Im2DRenderIndexedPrimitive 82409570`. Globals: `dgGGlobals.curCamera`
`0x82E3DD60`, `_RwD3D9D3D9ViewTransform` `0x82D0CA70`,
`_RwD3D9D3D9ProjTransform` `0x82CD1AB0`, `_RwD3D9StateCache` `0x82D0E3B0`
(`stage[0].curTexRaster` at `+72`, matching `d3d9rendst.c:90-132`). EA material
flag bit `0x0004` toggles `D3DDevice_SetPredication(0x2AAAAAAA)` around draws in
`sub_82701220`/`sub_82701448`, not alpha cutout.

Device state (device pointer is `r3` of the draw calls):

- Constant shadows: vertex `device + 0x780`, pixel `device + 0x1780`, 16 bytes per
  register. They hold the values for the draw being issued.
- Bound objects: index buffer `device + 12428` (`+0` flags bit 31 = index32,
  `+24` guest index data address), pixel shader `device + 12684`, vertex shader
  `device + 12688`.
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
- Cel lighting happens in the composite, from flags the world shaders write:
  × 0.75 (`c27`) when the G-buffer `.w` says cast shadow, × 0.55 (`c25`) when the
  0.25 flag in `.z` says N·L ≤ 0.125. E170 sets that flag only when its `c47.w`
  is at least 0.5; most detail materials have `c47.w = 0` and get no N·L shading
  (forcing it lowered SSIM on four levels). Native applies N·L to every material
  without detail parameters, which measured better than leaving them flat. Gamma
  space, no tone mapping, no ambient or rim. (Earlier notes said × 0.7 from
  `c252.x`; 0.7 is only the G-buffer `.w` value for "lit".)
- E170 output: same direct-color packing as the bump toon shader below, color =
  base × detail. `.w = 0.7` lit or `1.0` shadowed. Shadow: two 1024² maps; the one
  on `tf1` applies only where the normal's y > 0, the sun map on `tf0` only where
  N·L > 0, and only when `c47.z > 0.5`.
- Light direction: pixel constant `c36`, world space, one value per level
  (`(0.663, 0.643, 0.383)` here). Native reads it from `sub_8245EC68` uploads.
- Shadow maps: `sub_82706378` (args: pipeline, atomic, mesh section) draws the
  casters, depth only, with the projection in VS `c0`-`c3`. It fills two
  orthographic maps. The top-down map (depth along world y, `c0.x = 0.125`, about
  ±8 units) holds only characters (VS `47D846D84EC9C82E`, 48-byte skinned
  vertices); world shaders apply it on `tf1` where the normal's y > 0, giving
  blobs under the feet. The sun map (about ±16 units) holds chosen props: rigid
  meshes (VS `130A4B1639599136`, `916E…`, strides 28 and 36) and 56-byte skinned
  ones (`6622…`); world shaders apply it on `tf0` where N·L > 0 (railing and tree
  shadows on the Mob Rules sidewalk). Most static world casts nothing (none in
  Land of Chocolate). Both maps are 1024². The game makes nine compare taps
  and blends the four 2×2 sums by `frac(uv · 1024)`, which equals four bilinear compare
  taps half a texel from the center, then stores shadow as an on/off flag in
  the G-buffer, so edges come out hard and stepped. Native uses 1024² halves,
  the same four taps and a 0.5 threshold (Mob Rules 0.854 to 0.857). Native
  hooks `sub_82706378`, takes both matrices from it,
  records its rigid props as shadow-only items, and renders a 2:1 atlas (left
  top-down, right sun); skinned meshes go top-down when their stride is 48.
- Characters: skinned VS `5DB96C8D02C3ABAF`, PS `4BF67242D1BAAD3B`. Flat palette
  color, no N·L and no cast shadow. It flags two rim bands where the view term
  `((0.2 sat(N·(V + (o, 0, 0))) + b) / (1 + b))²` is small (V normalized, world x).
  Facing key light `c32` (N·L > 0) with `o, b = c33.x, c33.y` and at most `c33.z`
  it writes the 0.0625 flag, and the composite adds `c26 = 0.1` after the ink: a
  bright band on lit arms. Facing away with `o, b = c40.z, c40.y` and at most
  0.125 (literal) it writes 0.125, × 0.55: a grey band on the far side of shirts
  and pants. Both are off when `c39.w >= 0.5` (heads), `c47.x <= 0` or vertex
  red > 0.9. Land of Chocolate: `c32 = (0.83, 0.01, 0.56)`, `c33 = (-0.2, 0.34,
  0.1)`, `c40 = (id, 0.34, -0.2, 1)`. Native applies the rim only to draws with
  `4BF6`: Land of Chocolate's marshmallows are skinned but use another shader,
  and its constants put moving dark bands on them; literals `c252 = (1/1023, 32, 0, 0)`, `c253
  = (0, 1, 0.0625, 0.5)`, `c254 = (64, -1, 0.25, 0.9)`, `c255 = (0.2, 0.125,
  -0.0625, 0.01)`. Native ports both (`CharacterRim`); before, it darkened the
  lit band and drew no bright one, so the grey sat on the wrong side. Native adds
  the 0.1 before the ink, so ink on a lit rim stays black (the game's is 0.1).
  Paired same-moment Land of Chocolate shot: SSIM 0.98.
- Character face morphs: when VS `c39.w > 0.5` (heads), `5DB9` adds six morph
  targets to the position before skinning, weights `c38.xyzw` and `c39.xy`. Each
  target is a big-endian float3 offset per vertex in vertex streams 1-6, which
  the device holds in fetch constants 94 down to 89 (`device + 1152 + slot * 8`;
  stream 0 is 95). Land of Chocolate shows weights like 0.87/0.28 on Homer's head
  every frame. Without them native drew mouths and noses in the rest pose. Native
  blends the targets on the CPU (`AppendMorphOffsets`), stores the offsets in the
  bone buffer (four vertices per entry) and adds them by vertex index in the
  scene vertex shader; shadow casters skip them.
- Sampler roles in world shaders: `tf2` base texture at `uv0`, `tf0`/`tf1` shadow
  maps (3×3 PCF), `tf3` second texture (detail or normal map).
- Detail layer (`E170B95B0BC27F3C`, the main world shader): factor
  `1 + sign(d) * saturate(|d| * c46.rgb)` with `d = detail - c45.rgb`, times
  `c49.w`, applied to the base color. Coordinates `uv0 * c47.xy`, or world position
  projected along the dominant vertex normal (z wins, then y, else x → `(y, z)`)
  when VS `c46.w > 0.5`. The EA block parameters `0xC0852CFE`, `0x72EAB412`,
  `0x73EAB412` equal `c47`, `c46`, `c45`; `c49.w` comes from the pixel constant
  shadow at draw time. `c47.z` is the cast-shadow switch, not the detail
  strength: the hub street hedge has `c47 = (2, 2, 0, 1)` and still shows its
  leaf detail. Native used to drop the detail layer when `c47.z` was 0.
- Bump toon (`E1C255A88844EA9B`, the cobbles): tangent-space normal map on `tf3`
  (`n = normalize(n.x T + n.y cross(N, T) + c46.x n.z N)`, vertex tangent T), its
  own light vector `c44` (`(5, -300, -250)` for the plaza; the sun `c36` when
  `c44.w > 0.5` and `c44` is zero). With `d = saturate(n · c44)` unnormalized,
  `band = c45.w * (1 + [d > c45.x] + [d > c45.y] + [d > c45.z]) * c46.y`. Specular
  `|R·V|^c50.x * base.a * c47.x`, zeroed below `c46.z`, times `c46.w`, with
  `R = 2|n·L| n - L`. Color `saturate(band * base + spec)`, written directly (not
  through the palette): R and G packed as 5-bit fields, see the composite notes.
  It samples the shadow map only when `c47.y > 0.5`. Native ports this
  (`ShadeBumpToon`), finds it by the EA parameter `0xF98BC5D7` (`c44`) on a
  static mesh with a slot-23 texture, reads `c44`-`c47` and `c50` from the pixel
  constant shadow, and rebuilds T from screen-space derivatives.
- Composite `346B23B40037EB24` inputs: `tf3` G-buffer (2_10_10_10), `tf1` depth
  (24_8 float), `tf2` a 64×64 RGBA8 palette (lookups use texels 0-31
  in x and y), `tf4` the edge buffer, `tf0` its blur (see the ink notes).
  Constants: `c25 = 0.55`, `c26 = 0.1`, `c27 = 0.75`, `c20 = 140`, `c21 = 160`,
  `c22 = 0.1`, `c251 = (0.0225, 0.21, 1/64, 0)`, `c252 = (0, 0.95, 1/16, 0.5)`,
  `c253 = (-0.5, 0.25, 0.085, 0.05)`, `c254 = (32, 5, 1/32, 1)`,
  `c255 = (0.46, 0.9, 0.6, 0.125)`. G-buffer `.w` picks the mode:
  - `w >= 0.6`: direct color. `.y = (32 g5 + r5) / 1023`, read back as
    `G = g5/32 + 1/64`, `R = frac(32 y)` (1 when >= 0.95); `B = 5 * z'`, where `z'`
    is `.z` minus the 0.5 flag. `w >= 0.9` means shadowed (× 0.75).
  - `w < 0.6`: palette. Row `floor(32 y)`, column `floor(32 frac(32 y))`.
    `.z` holds flags weighted 0.5, 0.25, 0.125 (× 0.55) and 0.0625 (+0.1 added).
    `4694B841BD086307` (the main Mob Rules world shader, also in the house)
    writes this mode with no base texture: `.y` = `(32 floor(32 frac(2 v)) +
    floor(64 frac(u))) / 1023`, so `uv0` addresses the level palette directly;
    `.w` = 0.4 in cast shadow, 0.01 lit. Native draws these meshes with their
    material texture, a 64×64 8:8:8:8 palette per object set (not the
    composite's `tf2` itself, but the colors match). It reads those textures
    unfiltered at mip 0, as the composite's lookup does; filtering blended
    neighbouring cells (Mob Rules lane markings came out yellow instead of
    orange). SSIM: Big Super 0.78 to 0.79-0.80, Mob Rules about +0.004.
- Display gamma ramp: the frontbuffer is `k_2_10_10_10`, so the emulated swap
  passes every frame (HUD included) through the game's PWL gamma ramp
  (`DC_LUT_PWL_DATA`, 128 segments per channel; output `(base + delta * (x & 7)
  / 8) / 65535` for 10-bit input x). The game's ramp is not linear: it darkens
  shadows and lifts midtones (35 → 33, 21 → 16, 127 → 132, 76 → 80 in 8-bit
  terms). Native skipped it, which made most colours slightly off. The runtime
  now evaluates the ramp into a 1024-entry table each frame
  (`CommandProcessor::EvaluateGammaRamp`, `NativeGuestFrameInfo::gamma_ramp`);
  native draws composite and HUD into a 10-bit present target and a last pass
  (`kGammaHlsl`) applies the table. Land of Chocolate SSIM 0.956 to 0.964; the
  cobbles, walls, chocolate and cake then match emulated within 1-2 levels.
- Direct-color packing: E170, E902, D477, FB2D, 0E75, A0A8 and CD5E (and the
  bump toon E1C2) write red and green as 5-bit fields (`floor(32 min(c, 0.96))`)
  and the composite reads red as `frac(32 y)`, so green's field leaks into red
  (up to +6/255) and both band. Native now does the same round trip
  (`PackDirectColor`, flagged per draw in `morph_meta.z`): the pretzel dough
  went from (132, 117, 80) to (136, 117, 80), equal to emulated, and SSIM 0.964
  to 0.966. A0A8 and CD5E are checked only on the marshmallows; 62E1 also
  packs but its mode is unknown, so it is left out.
- Zero normals: some meshes store a zero normal (the hub's brick decals, the
  corner stones of the pink building and the building on the car park's right,
  all `4694`). The game's GPU keeps it at zero (`rsq` gives infinity and Xenos
  takes 0 × inf as 0), so N·L is 0 and the 0.55 band applies. Native replaced
  a zero normal with "up" in the decoder and the vertex shader, which left these
  lit (about 1.8x brighter than emulated). Found by zeroing `4694`'s `c46.x` in
  emulated, which lit exactly those pixels, then logging the GPU's vertex data.
  SPR_HUB_3 SSIM 0.934 to 0.956.
- Glow strips: `sub_82751E38` reserves vertex memory, draws with DrawVertices
  (return address `0x82751E7C`) and returns the pointer, so the game writes the
  vertices after the draw call. Pixel shader `1E3D21E625E808AD` (VS
  `458F2C9A0EEB7567`) draws triangle strips of 32-byte vertices: object-space
  float3 position, float alpha, float4 uv (xy used). Clip = `x c0 + y c1 + z c2
  + c3` (VS constants), colour = texture × (`c4.rgb`, `c4.w` × vertex alpha),
  drawn additive and alpha-blended. They make the pink light beam over the
  hub's Buddha collectible and white chunks in the Land of Chocolate pretzel
  burst (found by skipping shaders in emulated). Native reads the vertices at
  publish, keeps the game's clip x, y and w, and draws them in the particle
  pass (`CapturedParticleBatch::clip_space`). Land of Chocolate SSIM 0.966 to
  0.978.
- Pixel shader identity: the bound shader object (`device + 12684`) holds its
  data blob at +24 and the `0x102A1100` container header at +40; the header's
  program descriptor (offset at header + 24) gives the code offset in the blob
  and its size. XXH3 of that code is the runtime's shader hash
  (`PixelShaderHash`). Literal constants (`c251`-`c255`) live in the blob, not
  in the device's constant shadow.
- Sky: pixel shader `49EB` with vertex shader `FC18`. It lays two cloud layers
  (`tf1`, `tf2`; material texture slots 25 and 26) over the base sky (`tf0`) by
  their alpha, near layer first. Their UVs scroll by `c46 * c22.x` (vertex
  constants; `c46` is the material's speed, `c22.x` the game clock). The sky is in
  a static command buffer, so native refreshes the scroll from the live `c22.x` on
  each replay. Native binds the layers at `t4`/`t5` (Vulkan binding 20).
- Sky and far backdrop: `FC18` writes `z = w`, so the sky lies on the far plane.
  Native draws the sky with clip `z = 0` (reversed-Z far plane,
  `albedo_params.w` +2), so it fills only pixels nothing else covered; before
  that the sky dome hid the far backdrop (overworld mountains, cooling towers,
  the Uranus globe; `docs/images/overworld-backdrop-native.png`).
- Sky and ink (verified with a per-draw log of Treehugger): the game draws `49EB`
  after the edge search, its blur and the composite. Its `tf3` (screen position
  through `c23 = (0, 0, 1, 1)`) is the edge search's resolved output, so the sky
  skips the edge pixels. Earlier notes called `tf3` a backdrop mask; material
  slot 27 is only a placeholder. The cleared G-buffer composites to pure black
  and counts as palette mode with id 0, so it inks against any object whatever
  its flags. Silhouettes against the sky (roofs, trees, mountains) therefore get
  a solid black 1 px line on the background side at any distance, with no
  shoulder. Native writes the cleared edge value for the sky, treats id 0 as
  palette in the edge rule, and inks background pixels solid (`SceneInk`).
  Still open: the text on the Uranus ring spins in emulated, so the backdrop
  is animated (UV scroll or a moving mesh, not found yet); native draws it still.
- Per-draw switches in the world shaders, read from the constant shadow
  (`CaptureShaderSwitches`): `4694`/`E902` receive cast shadow when
  `c47.x != 0` and use the N·L band when `c46.x != 0`; `D477` (pretzel
  chocolate) shadow `c46.x`, band `c45.x`, and adds `c47.x max(R·V, 0)^c50.x
  * tex.a` with R the reflection of `normalize(V + (c40.z, 0, 0))`; `E170` shadow
  when `c47.z > c255.y` (band `c47.w >= c255.y`, literal unknown, so native keeps
  its heuristic there).
- Ink outlines: edge search `6116B6CC7219148B` reads the G-buffer (`tf0`, the
  composite's `tf3`) at four ±0.5 px offsets (`c20`-`c23` × `c50.x`, loop count 4).
  With point sampling the −0.5 taps land on the pixel itself, so only the right
  and lower neighbours count and a line sits on one side of a boundary. It writes
  1 or 0. Two palette pixels with the same id ink where `.y` (the palette cell)
  differs, unless either has the 0.5 flag in `.z` (vertex color blue ≥ 0.9);
  otherwise it inks where the `.x` ids differ, and the flag blocks that only when
  this pixel is direct-color. It never looks at normals. Every world shader takes
  the id base from `c49.z` when it is non-zero, else `c40.x`. Palette shaders
  write base / 1023; direct-color ones write
  `(base + 32 floor(32 frac(2 v1)) + floor(64 frac(u1))) / 2046`, with `(u1, v1)`
  the second UV set. Meshes without one (28-byte vertices) use vertex shaders
  that never write that interpolant, so it reads 0. Land of Chocolate's world uses
  four ids (463, 613, 708, 954), so most neighbouring meshes get no ink between
  them. The game sets `c40` before it runs a static command buffer, not inside
  it, so recorded draws read 0 at record time; native takes it from the device
  shadow at `sub_8245C7A0` (RunCommandBuffer). Native writes the flag, palette
  mode, palette cell and a hashed id to its RGBA8 edge target and applies the
  same rule in its composite. The game's G-buffer is 1x (`RB_SURFACE_INFO`
  MSAA 0), one sample at each pixel centre. Native renders 4x MSAA, so a pass
  (`kEdgePickHlsl`) takes sample 0's mode, cell and id instead of the averaging
  resolve, which inked both sides of a line and put ticks on slanted ones; only
  the flag keeps its coverage. On D3D12 sample 0 is moved to the pixel centre
  (`CenterSampleZero`, programmable sample positions), which makes native's
  fields match the game's G-buffer pixel for pixel on the Land of Chocolate sign.
  1 px strips of a palette cell (the sign's "C" tips) then ink as in the game;
  off-centre, they broke into dots. Vulkan keeps the standard positions.
- Emulated G-buffer readback: the edge search's `tf0` is `k_2_10_10_10_AS_16`
  (format 54), tiled, 8-in-32 endian; with `--readback_resolve=fast` guest memory
  holds it. Bits 0-9 are `.z`, 10-19 `.y`, 20-29 `.x`.
- Ink details that matter. The G-buffer `.x` is 10-bit, so a direct-color id
  reads `round((base + cell) / 2) / 1023` and matches a palette mesh of the same
  base when its second-UV cell is near the base. The shader picks the mode, not
  the texture: `E170` and `E902` write `.w >= 0.6` (direct) even when they sample
  a 64×64 palette (`PaletteMode` = 2). Neighbouring palette cells are one 8-bit
  step apart in native's edge target, and that counts as a difference. Thin
  flagged lines (Homer's hair zigzag and ear curl) are black geometry, not ink.
  Any flag coverage blocks ink, and the composite unmixes a partly flagged pixel
  against an unflagged neighbour (`UnmixFlagged`): with one covered sample in
  four it takes the line color, so the line stays solid and 1 px. SSIM: Mob
  Rules 0.879 to 0.890, Big Super 0.821 to 0.832. The hair still reads slightly
  heavier than in emulated.
- Palette shaders (`4694`, characters `4BF6`) also write the palette half
  (`frac(v) >= 0.5`) as the 0.25 bit of `.z`; the edge search adds it to the
  cell (`InkCell`), so folds between the halves ink (Land of Chocolate curtain).
  `4694` literals: `c252 = (0.39, 1024, 0, 0)`, `c253 = (1/1023, 0.125, 0.01,
  0.9)`, `c254 = (0.5, 1, 32, 64)`, `c255 = (0.5, -1, 0.25, -0.5)`. `.z = 0.5
  flag + 0.25 half + 0.125 c46.x band` (band: N·L <= 0.125); c46.x is 0 or 1 in
  Land of Chocolate and Mob Rules, below the edge search's 0.21, so the band
  never inks.
- `FB2DC319A4D877C5` (sign faces) is direct color (`.w` 1.0 lit, 0.7 shadowed)
  but writes the plain id `base / 1023` with no second-UV cell (`PaletteMode` 3).
  Literals `c252 = (0.9, 0.3, 0, 0)`, `c253 = (1/1023, 0, 0.25, 0.96)`, `c254 =
  (0.7, 0.125, 32, 1024)`, `c255 = (0.5, 1, 0.2, -0.5)`. Treating it as id + cell
  doubled the shop sign's outline.
- Glass and particles: the game draws them after the ink composite, so ink
  behind glass keeps the glass tint. Native draws them into a separate
  premultiplied layer (rgb over black, alpha = what still shows through) and
  the composite applies `inked × a + rgb` after the ink.
- The game's depth pre-pass (return address `0x826FF588`) draws world meshes with
  `RB_COLOR_MASK` 0 before the real draws. Scene capture skips draws with color
  writes off; drawn in color they z-fought the real draw with a stale ink id
  (hatching on the Land of Chocolate lamppost, stray lines elsewhere).
- Ink in the composite: `380049563CA2AB0A` averages the edge buffer over the
  pixel and its 1 px cross. The composite reads that blur on `tf0` and the edges
  on `tf4` and changes nothing where the blur is at most 0.05. Otherwise, with the
  ink fade below at most 0.1, color × (1 − 0.75 fade blur); on an edge pixel,
  color × (1 − fade); next to one, color × (1 − 0.75 fade (h + v)), where h and v
  average ten bilinear taps from −4.5 to +4.5 px along the row and the column
  (`c48 = 10`, `c50 = 1.5`). Lines are therefore black with a faint 1 px shoulder
  that darkens where edges crowd. Native does the same (`InkAmount`). Land of
  Chocolate SSIM 0.845 to 0.910.
- Distance fades in the composite. `tf1` is the reversed-Z depth
  (`n(f - z) / (z(f - n))`, near 0.1, far 2048). Ink strength is
  `saturate(140 d)` (`c20`) with `d` the nearest depth over a 1 px cross; at
  most 0.1 (`c22`) only the faint blur darkening is left. The cast-shadow factor is
  `1 - 0.25 saturate(160 d)` (`c21`); the 0.55 N·L factor does not fade. Native
  draws with the same projection, so its depth matches: the scene shader fades
  shadow from `SV_Position.z` and writes the ink fade to scene alpha (alpha-blended
  draws do not write alpha), and the composite takes the cross maximum. This
  removed most of the "haze" difference: far geometry in the game has little or no
  ink. SSIM: Mob Rules 0.79 to 0.84, Neverquest 0.76 to 0.83, Big Super 0.76 to
  0.78, Treehugger 0.86 to 0.87.
- Blended world shader `D8B18E4920409946` (VS `25B6C3F82DBEC496`, drawn from the
  transparent scope `sub_82701220`, normal alpha blend): color = texture on `tf0`,
  alpha = vertex alpha × `c40.w`. Where `|N·V| <= c49.x` it writes a grey rim
  `saturate(c49.y (1 - |N·V|))` at alpha 1 instead. In Bargain Bin its EA block has
  `5C56193F = (0, 0.75, 0, 0)` (so the rim never fires) and `8A5F5207 = 1`, and
  the mesh is a black card with vertex alpha 0 to 191 that darkens the back wall.
  Native multiplies blended draws' alpha by vertex alpha; before that the card
  covered the wall in solid black. The rim is not ported.
- Shop glass `1A994434D48A5E92` (VS `93C5368C1250A317`, transparent scope) does
  the same with texture alpha: color = `tf0`, alpha = `c40.w` × texture alpha ×
  vertex alpha, no lighting. Native finds it by the EA block's render states
  (`rs6 = 0`, `rs9 = 1`, `rs10 = 0`), reads `c40.w` from the pixel constant
  shadow and draws it unlit (`CapturedDrawItem::glass`). It used a fixed 0.16
  opacity before, which hid the glass. The game culls the glass's back faces
  (`PA_SU_SC_MODE_CNTL` bit 1, front = CCW); native reads that register from the
  device shadow at `device+10568` (depth control at `+10548`, blend at `+10552`)
  and culls blended draws the same way. The glass also writes depth
  (`RB_DEPTHCONTROL` bit 2), so a pane behind an earlier one fails the depth
  test; native honours that bit for blended draws (`CapturedDrawItem::depth_write`).
  Without it, two panes stacked their tint where you look through the front
  window at the shop's side.
- Not fog: `6EE63F07B15045C3` is a full-screen pass that turns depth into
  view distance and outputs `c0.rgb` with alpha `c0.w saturate((z - c1.x) c1.y)`
  (`c0 = (0.6, 1, 0.8, 0.4)`, `c1.x = 50`, `c1.y = 1/110`, `c2` = near/far
  terms). Skipping it, `7DB98E37533CE904` (same constants, drawn with it by
  `sub_8276A820`) or every pass after the composite left the emulated Mob Rules
  frame unchanged, so neither of them draws the remaining paleness of far
  buildings.
- Water (Big Super): pixel shader `D7A9826BB002FEE6`, VS `622AD09352ED2366`,
  normal alpha blend, found by skipping shaders in emulated. Two layers, `tf0`
  at `uv * c46.xy + off.xy` and `tf1` at `uv * c46.zw + off.zw` (VS constants),
  with `off = c47 t + c45 (sin, cos, sin, cos)(2 pi c43 t)` and `t = c22.x`.
  PS `c42.x` picks the mix (`a0 = tf0.a c42.y`, `a1 = tf1.a c42.z`): below 0.5
  `a0 t0 + (1 - a0) a1 t1`, below 1.5 `a0 t0 + a1 t1`, below 2.5 (foam)
  `a0 t0 tf0(uv1) + max(c42.z (tf1.a(2 uv0) + tf1.a(2 uv1)) - 1, 0)`, else `t0`.
  Color `saturate(mix * c42.w)`, alpha = vertex alpha. Big Super's meshes use
  `c42.x` 0, 1.8 and 2. The VS also pushes vertices along the normal by
  `c44.x sin(2 pi t c44.y x) + c44.z cos(2 pi t c44.w z)` (object space, at
  most about 0.05); native ports the rest (`WaterColor`, layers on `t4`/`t5`)
  but not this wave.
- Liquid chocolate (Land of Chocolate river and falls): pixel shader
  `75925DEDE5E2E472`, VS `1D27DD4F969FC28A`, normal alpha blend, z write. Same
  layers as the water with PS `c44` in place of `c42` (Land of Chocolate: mode 0,
  `tf0` and `tf1` the same texture at `c46 = (2, 2, 1, 1)`), UVs scrolled by
  `c47 t` only. It lights the mix through a normal map on `tf2` at `uv0 * c43.y`,
  `n = normalize(x T + y cross(N, T) + c43.x z N)` after normalizing all four
  channels: color `saturate((c43.z |N.V| mix + c43.w |R.V|^c50.x) c44.w)`, `R`
  the reflection of `L` about `n` with `|n.L|`, `L = c42.xyz` when longer than
  0.1, else the sun `c36` when `c42.w > 0.5`, else `-N`. Values here: `c43 = (1,
  1, 1.5, 0.12)`, `c50.x = 100`, `c42 = (0, 0, 0, 1)`. Literals `c254 = (1, -1,
  0, 0)`, `c255 = (2, 0.5, 1.5, 0.1)`. Native ports it (`LightLiquid`, normal map
  on `t3`, tangent from screen derivatives); its VS has the water's vertex wave
  (`c45`, zero here), not ported.

## Other levels (sweep of 2026-12-08, after the palette change)

Captured with `--quick_launch_level=<id>` (ids in `simpsons/src/debug_menu.cpp`),
native at `frame_delay=900` against emulated at about 32 s. Timed or busy levels
(EIGHTY_BITES, COLOSSAL_DONUT, GRAND_THEFT_SCRATCHY, RHYMES_WITH_COMPLAINING) reach
different moments in the two runs, so their SSIM says little. Fights make
TREEHUGGER and MOB_RULES vary too (0.80 to 0.88 between runs of one build, from
enemy positions and HUD hints alone). CHEATER never showed a
3D scene within 70 s and DOLPHINS never reached frame 900; both need a longer run.

| Level | SSIM | Level | SSIM |
|---|---|---|---|
| BARTMAN_BEGINS | 0.79 | BARGAIN_BIN | 0.86** |
| TREEHUGGER | 0.87 | NEVERQUEST | 0.84 |
| MOB_RULES | 0.85 | MEDAL_OF_HOMER | 0.62 |
| SPRINGFIELD_STOOD_STILL | 0.36* | BIG_SUPER | 0.77-0.80 |
| SPR_HUB (the house) | 0.86 | LAND_OF_CHOCOLATE | 0.85 |

\* A fight moved the camera between runs (0.57 in an earlier sweep); not a
rendering change.

\*\* After the vertex alpha change (was 0.62 against the same emulated shot).
Runs of one build vary here too: 0.63 and 0.81 before the change.

Medal of Homer (0.62, not yet investigated): native gives the characters long
slanted shadows where the game shows small blobs, and Bart's cape is missing.

Differences seen in several levels:

- Extra ink between terrain pieces and on rugs (Treehugger, Neverquest, Big Super,
  the house): partly fixed by the vertex color flag; grass/path borders in
  Treehugger still get ink.
- Far buildings are still slightly paler in emulated (Mob Rules) after the ink
  fade; source not found (see "Not fog" above).
- Missing effects: particles, torch fire, light cones (Bartman Begins), dust.
- Far backdrops were hidden by the sky dome; the overworld's now draw (see the
  sky notes). Not rechecked: the tree line in Neverquest, the church spire in
  Springfield Stood Still and the smokestacks in Grand Theft Scratchy. The dark
  crack-line layer on cave and cliff walls (Bartman Begins, Big Super) is still
  missing.
- Lane markings get ink outlines in native but not in emulated (Mob Rules).
- Native runs sometimes show a "Connect Controller" message that emulated runs do
  not; not investigated.

## Debugging techniques that work

- `--dump_shaders=<dir>` writes microcode disassembly (`*.ucode.frag/.vert`).
- To return to one spot across launches: the debug menu's Teleport page has
  "Save position" (writes `teleport_position` to the config) and "Go to saved
  position" (cheats on).
- Per-draw GPU state: add a temporary block in `D3D12CommandProcessor::IssueDraw`
  (it sees all draws). Write to a file with `fprintf`; `REXLOG_*` lines from that
  path get dropped.
- Guest-side checks: temporary `REX_FUNC` overrides calling `__imp__sub_X`, and
  env-var gated skips to bisect which function draws something. An override
  needs `REX_EXTERN(sub_X);` before it, or it gets a C++ name and never runs.
- Emulated-side bisecting: a temporary block in `IssueDraw` that returns early
  for chosen pixel or vertex shader hashes shows which pass draws a feature.
  Resolved render targets stay on the GPU, so guest memory dumps of shadow
  maps read as zeros.
- Draw telemetry: `--draw_telemetry=true`. It does not count draws replayed from
  static command buffers.
- To find which native draw covers a pixel: a temporary block in the renderer's
  draw loop that replaces each item's color with a hash of its index (white
  texture) and writes the item list to a file; match the pixel's color direction
  against the list (cel shading only scales it). `--native_render_debug_view=1`
  shows whether geometry is there at all.
- In bash heredocs on Windows, `"\n"` inside Python replacement strings can turn
  into real newlines in C++ sources; check the result before building.

## Open work (most useful first)

1. Remaining paleness of far geometry (see "Not fog" above).
2. Check the other palette-mode writers (`A0A8…`, `E902…`, `D477…`, `FB2D…`,
   `6EB5…`) against native's material textures.
3. Land of Chocolate shop sign: the ink matches emulated pixel for pixel, but a
   faint 1 px darker line joins the tips of the "C" crescent in native. It is
   color, not ink: the 4x MSAA color resolve blends in a sub-pixel strip of the
   brown wall (cell 615) that the game's 1x render misses. Mob Rules and Big
   Super are not yet checked against the edge-pick and snap changes, and Vulkan
   keeps sample 0 off-centre.
4. APT/Flash 2D HUD pieces (checklist icon, glow) and truncated objective text
   after inline button icons (`sub_826BE8C0`).
5. Far backdrop: the spinning Uranus ring text (see the sky
   notes).
6. 3D particles and billboards. Particles from
   `sub_82772CA8` (call site `82773394`) are in progress, uncommitted: see
   `docs/native-particles.md`. Glow strips are drawn (see the verified facts).
   Still missing in the hub (SPR_HUB_3, live): a white star flare on the pipes;
   native's Buddha beam is a little fainter than emulated's (cause not found,
   the beam pulses, so the shots may just be at different moments).
7. Springfield hub street (`SPR_HUB`, debug menu teleport to
   `-44.65, -0.00, 22.05`): native draws two things lighter than emulated.
   - The streak lines on City Hall's blue windows are white in native and a
     darker grey in emulated.
   - The lamppost pole and arm are lighter in native.
   A native pick puts both in one `4694` draw with a 64×64 material texture
   (the lamp base is a separate `4694` draw; the window panes are `E902`).
   Skipping `4694` in emulated blacks out the lamppost and several building
   fronts, so the game draws them with `4694` too. Cause not found. Untested
   lead: native samples the whole 64×64 material texture at `uv0`, while the
   composite looks up only texels 0-31 and gets the palette half from the
   0.25 bit of `.z`; check which cells these draws hit and what the composite
   returns for them.
8. Colours after the gamma ramp and direct-color packing (see the verified
   facts): recheck the other levels, the hub items in 7 included, and whether
   62E1 is direct color. Land of Chocolate's remaining differences are the
   smoke particles and the animated chocolate river. Vulkan runs the same
   passes (parity bench passes) but its colours are not compared yet.
