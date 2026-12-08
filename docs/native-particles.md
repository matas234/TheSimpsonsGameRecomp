# Native particles: status and notes

Work in progress, parked until more of Land of Chocolate matches emulated. The
code is uncommitted in the working tree (see "Code" below).

Test case: Land of Chocolate, the bunny jumping through the pretzel
(`--quick_launch_level=LAND_OF_CHOCOLATE`, START at 7 s, A at 10.5/13/15.5 s;
the burst happens about 24-30 s after launch).

## What matches emulated

- Small purple sparkles and the particles that land on the floor.
- The big dust puff: position, timing, colour, and the dimmed part behind the
  pretzels.
- Ink outlines fade under the dust cloud, as in emulated.
- The white chunks thrown off the top of the burst.

## What does not

- Pretzel crumbs. Emulated shows dozens of small brown and white crumbs in the
  burst and on the floor; native has none. They do not come from this particle
  shader: native accepts every `82773394` draw (1883 alpha draws in a run against
  1887 in emulated, 0 rejected, peak about 180 particles a frame). Probably small
  meshes from another draw path. Next step: in emulated, skip draws by shader
  hash in `IssueDraw` during the burst and compare captures.
- Soft edges. Where the puff crosses a pretzel, the game fades over a few pixels
  (four depth taps); native switches hard between the in-front and behind parts.
- The `c10.z != 0` texture coordinate variant (ucode 70-76) is not transcribed;
  `ParticleConstantsSupported` rejects those draws. None appeared in this scene.
- The glow over the Chocolate Shoppe sign and the checklist icon are HUD (APT),
  not particles. An older CLAUDE.md note said skipping `82773394` removes that
  glow; it does not.

## How the game draws particles

- `sub_82772CA8` calls DrawVertices (`sub_8244CF78`) from return address
  `0x82773394`. Primitive 13 (quad list), stride 64 bytes, one record per
  particle, four vertices per record.
- The CPU writes the records after it issues the draw, so they read as zeros at
  draw time. Native stores the physical address at draw time and reads the
  records when the frame is published.
- Device shadow: VS constants at `device+0x780`, PS constants at `device+0x1780`,
  vertex fetch constant at `device+1912` (address = `w0 & 0x1FFFFFFC`), stride
  byte at `device+12520` (times 4), blend control at `device+10552`.
- Blend `00010106` = additive (src alpha, one); `00010706` = alpha blend
  (src alpha, inverse src alpha).

### Vertex shader 6F79F4AB2FC4F35E

- Particle index = `trunc(0.25 * (vid + 0.5))`; only the corner (0-3) matters
  for a vertex.
- Record dwords: 0-3 `r6`, 4-7 `r9`, 8-11 `r2` with x and z swapped, 12-14
  `r5.xyz`, 15 the RGBA8 colour (x = low byte).
- Literal constants (not in the device shadow; read from the emulated register
  file):
  - c251 = (0.25, 2.71828, -0.00894028, 0.159155)
  - c252 = (0, 1, 6.28319, 4)
  - c253 = (-0.5, -3.14159, 0.5, 0.109918)
  - c254 = (0.5, -3, -2, -0.5)
  - c255.x = 0.00784314
- Output position = `r0.x*c6 + r0.y*c5 + r0.z*c4 + c7`, so view space is
  `(r0.z, r0.y, r0.x)` with `r0.x` the depth. Native uses that view position
  with its own projection.
- The ucode 70-76 path only writes `o0.zw`, which neither pixel shader reads.

### Pixel shaders

- `9D8ED915F49DD977`: `out = 2 * tex * colour`.
- `3E6C0912CA954C51`, chosen when `c25.x >= 0` (seen as 0.4 with blend
  `00010706`): four depth taps at the particle's screen position (ucode 55-62),
  then `rgb = 2 * fade * tex * colour` with `fade = lerp(c25.x, 1, visible)`.
  Alpha stays `2 * tex.a * colour.a`. Behind geometry the particle shows
  dimmed, not hidden. Native draws such batches twice: once with depth test
  `GreaterEqual` at full colour, once with `Less` and RGB times `c25.x`.

## Code (uncommitted)

- `simpsons/src/native/particle_shader.{h,cpp}`: CPU transcription of the VS,
  checked against the Python version on dumped draws.
- `scene_capture.{h,cpp}`: `RecordParticleDraw` (deferred records),
  `BuildParticleBatches` at publish, `CapturedParticleVertex`/`Batch`.
- `shaders/native_shaders.h`: `kParticleHlsl`, `kParticleVsGlsl`,
  `kParticlePsGlsl`.
- `simpsons_native_renderer.cpp`: particle pipelines (additive/alpha x
  behind x MSAA), a vertex ring, and a pass after the alpha draws (Pass 1C).
  Alpha particles write HDR alpha with inverse source alpha so they fade the
  ink like emulated; additive ones leave it alone.
- Temporary diagnostics to remove before committing: `SIMPSONS_PARTICLE_DUMP`
  and `SIMPSONS_PARTICLE_LOG` blocks in `scene_capture.cpp`, the dump in
  `tools/rexglue-sdk/src/graphics/d3d12/command_processor.cpp` (plus its added
  includes), and `SIMPSONS_SKIP_NI_LR` in `draw_telemetry.cpp`.

## Comparing frames

A short burst of window captures from each mode shows timing differences that a
single bench shot misses. The script launches the game with the bench's button
schedule, grabs the `simpsons [` window every 0.2 s with `PrintWindow`
(`PW_RENDERFULLCONTENT`, so it works when covered), and writes raw BGRA frames.
Native frame 12 lined up with emulated frame 37 in one pair of runs; match frames
by content, since start-up time differs between modes. Running both modes at once
crashed the emulated one once; run them one after the other.
