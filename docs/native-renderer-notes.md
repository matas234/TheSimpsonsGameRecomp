# Native renderer technical notes

Verified RenderWare 3.7.0.2, Xbox 360 XDK, and shader details for
`SimpsonsNativeRenderer` (`simpsons/src/native/`). Keep `CLAUDE.md` focused on
rules, commands, and testing; put reverse-engineered shader/engine facts here.

## Engine, XDK, and RenderWare 3.7.0.2 map

- **Engine version:** RenderWare 3.7.0.2 (build 45; clump chunk stamp
  `0x1C02002D`), not 4.x. Standard skin (`0x116`), HAnim (`0x11E`), and
  material effects (`0x120`) plugins plus EA plugins `0xEA13`, `0xEA15`,
  `0xEA16`, `0xEA2E`, `0xEA33`. No model uses the SDK toon plugin (`0x12E`).
- **XDK addresses** (confirmed in use): `D3DDevice_Clear 82453C30`,
  `Resolve 82455570`, `Swap 824544F0`, `DrawIndexedVertices 8244D360`,
  `DrawVertices 8244CF78`, `SetTexture 824408E0`, `SetPixelShader 82445278`,
  `SetIndices 8243C768`, `SetPredication 82467450`,
  `RunCommandBuffer 8245C7A0`. `RecordClearColor` sits on `sub_824529C0`, which
  is not Clear; all gameplay clears are black and the sky is a mesh.
- **RenderWare 3.7.0.2 addresses & globals** (verified against `rwsrc-v3.7.0.2`):
  - Functions: `RwD3D9SetStreamSource 823EEBD8`, `RwD3D9SetTransform 823EF028`,
    `_rwD3D9CameraBeginUpdate 823F00C0`, `RwCameraSetViewWindow 823F1C98`,
    `RwFrameUpdateObjects 823F2460`, `RwFrameGetLTM 823F2540`,
    `RwMatrixInvert 823F3DC8`, `RwD3D9DrawIndexedPrimitive 823F49D0` (calls
    `DrawIndexedVertices` with `lr = 0x823F4A78`), `RwD3D9DrawPrimitive
    823F4B60` (`lr = 0x823F4C00`), `RwD3D9DynamicVertexBufferLock 823FC848`,
    `_rwD3D9RenderStateFlushCache 82400040`, `RwD3D9SetRenderState 82400170`,
    `RwD3D9SetTextureStageState 824001E0`, `RwD3D9SetTexture 82401AF0`,
    `rxD3D9Im2DRenderFlush 82408CC0`, `_rwD3D9Im2DRenderLine 82408EB0`,
    `_rwD3D9Im2DRenderTriangle 824090A8`, `_rwD3D9Im2DRenderPrimitive 82409308`,
    `_rwD3D9Im2DRenderIndexedPrimitive 82409570`.
  - Globals: `dgGGlobals.curCamera` `0x82E3DD60`, `_RwD3D9D3D9ViewTransform`
    `0x82D0CA70`, `_RwD3D9D3D9ProjTransform` `0x82CD1AB0`, `_RwD3D9StateCache`
    `0x82D0E3B0` (`stage[0].curTexRaster` at `+72`).
  - EA material flag bit `0x0004` toggles `D3DDevice_SetPredication(0x2AAAAAAA)`
    around draws in `sub_82701220`/`sub_82701448`, not alpha cutout.
- **Device state shadow** (`r3` = `D3DDevice*` on draw calls):
  - Vertex constants: `device + 0x780`, pixel constants: `device + 0x1780`
    (16 bytes/register). `sub_8245EC68(device, dirty_mask, first_register, shadow)`
    uploads 4-register groups (bit 63 = group 0; `0x4000` VS, `0x4400` PS).
  - Vertex fetch constants: `device + 1152 + slot * 8` (stream 0 = slot 95;
    morph streams 1–6 = slots 94 down to 89). Stream 0 stride byte:
    `device + 12520` (in dwords, × 4).
  - Register shadow: `RB_COLOR_MASK` `device + 10460`, `RB_DEPTHCONTROL`
    `device + 10548` (bit 2 = Z write), `RB_BLENDCONTROL0` `device + 10552`,
    `PA_SU_SC_MODE_CNTL` `device + 10568` (bit 1 = back-face cull, front CCW).
  - Bound objects: index buffer `device + 12428` (`+0` bit 31 = index32, `+24`
    guest index address), pixel shader `device + 12684`, vertex shader
    `device + 12688`.
  - **Shader hash:** `XXH3_64bits` over guest microcode bytes (`PixelShaderHash`).
    Shader object has data blob at `+24` and `0x102A1100` container header at
    `+40`; program descriptor at `header + *(header + 24)` gives code offset and
    size. Literals (`c251`–`c255`) live in the blob, not the constant shadow.

## G-buffer and pixel shader classification

World and character shaders write a packed `k_2_10_10_10` G-buffer resolved once
per frame by composite `346B23B40037EB24`. Every G-buffer shader reads the base
ink ID from `c49.z` if non-zero, else `c40.x`.

| Pixel shader | G-buffer `.w` | G-buffer `.x` (ink ID) | `PaletteMode` | 5-bit RGB pack | Role |
|---|---|---|---|---|---|
| `4694B841BD086307` | Palette (`< 0.6`) | Plain `id / 1023` | `1` | No | World palette |
| `4BF67242D1BAAD3B` | Palette (`0.0`) | Plain `id / 1023` | `1` | No | Characters (`eye_shading="clean"`) |
| `9C0E6CF3A21EB196` | Palette (`0.0`) | Plain `id / 1023` | `1` | No | Characters (unpatched original) |
| `FB2DC319A4D877C5` | Direct (`0.7`/`1.0`) | Plain `id / 1023` | `3` | Yes | World direct plain-ID (sign faces) |
| `6EB50C0DF537A62C` | Direct (`>= 0.7`) | Plain `id / 1023` | `3` | Yes | Skinned textured character parts (e.g. Kearney's scalp) |
| `0E75861B8A58C6E5` | Direct (`0.7`/`1.0`) | Plain `id / 1023` | `3` | Yes | World direct plain-ID (`c43`/`c44` variant of `FB2D`) |
| `3F89121E43D17A53` | Direct (`1.0`) | Plain `id / 1023` | `3` | Yes | Unshadowed direct plain-ID |
| `E170B95B0BC27F3C` | Direct (`0.7`/`1.0`) | `(id + cell(uv1)) / 2046` | `2` / `0` | Yes | Main detail world shader |
| `E902670C54F23E05` | Direct (`>= 0.7`) | `(id + cell(uv1)) / 2046` | `2` / `0` | Yes | Shadowed world direct |
| `D47763174A0A2B92` | Direct (`>= 0.7`) | `(id + cell(uv1)) / 2046` | `2` / `0` | Yes | Glossy direct (pretzels/chocolate) |
| `E1C255A88844EA9B` | Direct (`>= 0.7`) | `(id + cell(uv1)) / 2046` | `2` / `0` | Own path | Bump toon (cobbles) |
| `A0A8E6C3F172FDAA` | Direct (`>= 0.7`) | `(id + cell(uv1)) / 2046` | `2` / `0` | Yes | Skinned direct + UV1 cell |
| `CD5EA3497774BA76` | Direct (`>= 0.7`) | `(id + cell(uv1)) / 2046` | `2` / `0` | Yes | Skinned direct + detail + UV1 cell |
| `62E1393EE3354574` | Direct (`1.0`) | `(id + cell(uv1)) / 2046` | `2` / `0` | Yes | Unshadowed glossy direct + UV1 cell |
| `907EE6BD920E5370` | Direct (`1.0`) | `(id + cell(uv1)) / 2046` | `2` / `0` | Yes | Unshadowed direct + UV1 cell |

`PaletteMode` `2` is used when a cell-ID direct shader samples a 64×64 8:8:8:8
palette texture (keeps unfiltered point lookup while staying in direct-color
edge mode); otherwise `0`.

## Shading, composite, and materials

- **Composite `346B23B40037EB24`:** Reads `tf3` G-buffer, `tf1` reversed-Z depth
  (`24_8` float, near 0.1, far 2048), `tf2` 64×64 RGBA8 palette (lookups address
  texels 0–31), `tf4` edge mask, `tf0` blurred edge mask. Constants: `c25 = 0.55`
  (N·L band), `c26 = 0.1` (lit character rim), `c27 = 0.75` (cast shadow),
  `c20 = 140` (ink distance fade), `c21 = 160` (shadow distance fade),
  `c22 = 0.1` (soft-ink threshold). Shaded in gamma space, no tone mapping.
  - `w >= 0.6` (direct): `.y = (32 g5 + r5) / 1023`, unpacked as
    `G = g5/32 + 1/64`, `R = frac(32 y)` (`1` if `>= 0.95`), `B = 5 * z'`
    (`z'` strips the `0.5` no-ink bit). `w >= 0.9` = shadowed (× 0.75).
    `PackDirectColor` in `native_shaders.h` reproduces the 5-bit banding and
    green-into-red leak (`+6/255`).
  - `w < 0.6` (palette): row `floor(32 y)`, col `floor(32 frac(32 y))`. `.z`
    holds flags: `0.5` no-ink, `0.25` palette half (`frac(v) >= 0.5`),
    `0.125` dark band (× 0.55), `0.0625` lit rim (`+0.1`). Native reads 64×64
    8:8:8:8 material textures unfiltered at mip 0.
- **Display gamma ramp:** Emulated swap applies the game's 128-segment PWL LUT
  (`DC_LUT_PWL_DATA`) to the `k_2_10_10_10` frontbuffer (darkens shadows, lifts
  midtones). `CommandProcessor::EvaluateGammaRamp` evaluates it into a 1024-entry
  table; native applies it in `kGammaHlsl` after composite and 2D HUD.
- **Per-draw switches (`CaptureShaderSwitches`):**
  - `4694` / `E902`: cast shadow `c47.x != 0`, N·L band `c46.x != 0`.
  - `D477`: cast shadow `c46.x != 0`, N·L band `c45.x != 0`, specular
    `c47.x max(R·V, 0)^c50.x * tex.a` with `R` reflecting `normalize(V + (c40.z, 0, 0))`.
  - `E170`: cast shadow `c47.z > 0.5`; N·L band threshold `c47.w >= c255.y`
    (native keeps its non-detail heuristic).
- **Light direction:** Pixel constant `c36` (world space, one per level), read
  from `sub_8245EC68` uploads.
- **Zero normals:** Some `4694` meshes (brick decals, building corner stones)
  store `(0, 0, 0)`. Xenos evaluates `0 * rsq(0) = 0` so N·L = 0 (0.55 band);
  native preserves zero normals (`NormalizeOrZero`) rather than replacing them
  with `+Y`.
- **Detail layer (`E170`):** Base × `(1 + sign(d) * saturate(|d| * c46.rgb))`
  with `d = detail - c45.rgb`, scaled by `c49.w`. UVs = `uv0 * c47.xy` or
  dominant-normal world projection when VS `c46.w > 0.5`. EA params
  `0xC0852CFE`/`0x72EAB412`/`0x73EAB412` map to `c47`/`c46`/`c45`.
- **Bump toon (`E1C2`, cobbles):** Normal map on `tf3`, light `c44` (or `c36`
  when `c44.w > 0.5` and `c44 == 0`), 4-step band from `c45`/`c46.y`, specular
  `c47.x`/`c50.x`/`c46.zw`, shadows when `c47.y > 0.5`. Matched by EA param
  `0xF98BC5D7` on a static mesh with a slot-23 texture (`ShadeBumpToon`).
- **Characters (`5DB9` VS, `4BF6` PS):** Flat palette color, no N·L, no cast
  shadow. Two view-offset rim bands (`CharacterRim`) gated off when `c39.w >= 0.5`
  (heads), `c47.x <= 0`, or vertex red `> 0.9`. When VS `c39.w > 0.5`, `5DB9`
  adds 6 CPU-blended float3 morph targets (`c38.xyzw`, `c39.xy`) from streams
  1–6 (`AppendMorphOffsets`).
- **Sky (`49EB` PS, `FC18` VS):** Drawn after the ink composite; `tf3` is the
  edge mask so the sky skips edge pixels. Two cloud layers (`tf1`/`tf2`, slots
  25/26) scroll by `c46 * c22.x` (refreshed on static command buffer replay).
  `FC18` outputs `z = w` (far plane); native writes reversed-Z `z = 0` and
  cleared edge data so far backdrops show in front and silhouettes ink solid.
- **Glass, blended world, water, and glow strips:**
  - Drawn into a separate premultiplied layer applied after ink (`inked * a + rgb`).
  - `D8B18E4920409946` (blended world): alpha = `c40.w * vertex.a` (grey rim not
    ported). `1A994434D48A5E92` (shop glass): unlit, `c40.w * tex.a * vertex.a`,
    honours `PA_SU_SC_MODE_CNTL` back-face cull and `RB_DEPTHCONTROL` Z-write.
  - `D7A9826BB002FEE6` (water, VS `622A`) and `75925DEDE5E2E472` (liquid
    chocolate, VS `1D27`, normal-lit on `tf2`): two scrolling/wobbling layers
    ported in `WaterColor`/`LightLiquid` (small VS vertex wave not ported).
  - Glow strips (`1E3D21E625E808AD`, VS `458F`): `sub_82751E38` (`lr = 0x82751E7C`)
    writes 32-byte vertices after `DrawVertices`; native reads them at publish
    (`CapturedParticleBatch::clip_space`).
  - Depth pre-pass (`lr = 0x826FF588`): draws with `RB_COLOR_MASK == 0`; scene
    capture skips these so they do not z-fight with stale ink IDs.

## Shadows and ink outlines

- **Shadow maps (`sub_82706378`):** Two 1024² orthographic maps packed into a
  2:1 atlas in native: left = top-down character map (48-byte skinned meshes,
  applied on `tf1` where `N.y > 0`), right = sun map (rigid casters + 56-byte
  skinned meshes, applied on `tf0` where `N.L > 0`). 4 bilinear compare taps
  with a 0.5 threshold produce the game's hard stepped shadows.
- **Edge search (`6116B6CC7219148B`) & blur (`380049563CA2AB0A`):**
  - Reads G-buffer at ±0.5 px (point-sampled → right and bottom neighbours).
  - Two palette pixels with the same ID ink where `InkCell(uv0)` (cell +
    `frac(v) >= 0.5` half-bit) differs unless either pixel has the no-ink flag
    (`vertex.b >= 0.9`). Otherwise inks where IDs differ (flag blocks only when
    center pixel is direct-color). Cleared background (ID 0) counts as palette.
  - Composite darkens edges by `fade = saturate(140 * max_cross_depth)` and
    neighbours by a 10-tap row/column shoulder (`InkAmount`). Cast shadows fade
    with `saturate(160 * depth)`.
  - **MSAA handling:** Game G-buffer is 1×; native runs 4× MSAA and uses
    `kEdgePickHlsl` to take sample 0's mode/cell/ID while keeping averaged flag
    coverage (`UnmixFlagged` keeps thin flagged geometry like Homer's hair solid).
    On D3D12, `CenterSampleZero` moves sample 0 to pixel center; Vulkan uses
    standard sample positions.
  - **Emulated G-buffer readback:** `--readback_resolve=fast` keeps `tf0` in
    guest memory (`k_2_10_10_10_AS_16`, format 54, tiled, 8-in-32 endian; bits
    0–9 `.z`, 10–19 `.y`, 20–29 `.x`).

## Open work

1. **Far geometry paleness (Mob Rules):** Skipping full-screen depth passes
   `6EE63F07B15045C3` and `7DB98E37533CE904` (`sub_8276A820`) did not remove it;
   source still unknown.
2. **Springfield hub street (`SPR_HUB`, `-44.65, 0, 22.05`):** City Hall window
   streaks and the lamppost pole/arm (`4694`, 64×64 palette) render lighter in
   native than emulated. Untested lead: native samples the full 64×64 texture
   while composite `346B` indexes texels 0–31 and uses `.z`'s 0.25 half-bit.
3. **Particles & HUD polish:** Missing pretzel crumbs in Land of Chocolate burst
   (not from `82773394`; see `docs/native-particles.md`), soft depth-edge fade
   on dust puffs, white star flare on hub pipes (`SPR_HUB_3`), and APT/Flash 2D
   HUD pieces (checklist icon, glow, truncated text after inline icons in
   `sub_826BE8C0`).
4. **Far backdrop animation:** Spinning text on the Uranus ring is currently
   static in native.
5. **Cross-level parity (from earlier sweep, not yet rechecked with
   `ssim_suite.py`):** Medal of Homer (slanted character shadows, missing Bart
   cape), Treehugger (grass/path border ink), Mob Rules (ink on lane markings),
   Bartman Begins / Big Super (dark cave/cliff crack-line layer), and Vulkan
   colour parity vs emulated.
6. **Land of Chocolate sign MSAA hairline:** Faint 1 px dark colour seam between
   the "C" tips from 4× MSAA blending a sub-pixel brown wall strip that 1×
   emulated misses.
