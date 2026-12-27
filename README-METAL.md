# Metal renderer for S.T.A.L.K.E.R. Anomaly (macOS / Apple Silicon)

A native Metal renderer for **Anomaly 1.5.3**. It runs the X-Ray R2 deferred
pipeline directly on Metal: Anomaly's DX9 `r2\` HLSL is compiled at runtime
(DXC → SPIR-V → SPIRV-Cross → MSL) and cached on disk.

- Engine binary: `build-gl/bin/xr_3da`
- Metal layer: `src/LayersMetal/` (`xrRenderMetal` runtime, `xrRenderPC_Metal` backend)
- Shared deferred renderer: `src/LayersOGL/xrRender_R2`, `src/LayersOGL/xrRender`

## Build and run

```sh
cmake -S . -B build-gl -DCMAKE_BUILD_TYPE=Release \
      -DXRAY_RENDERER_METAL=ON -DXRAY_RENDERER_GL=ON
cmake --build build-gl -j 12

data/deploy_gamedata.sh ../Anomaly      # shader + options-menu overlays
scripts/run_metal.sh                    # runs xr_3da from the Anomaly folder
```

Metal is the default renderer. `-renderer gl` (or `XR_RENDERER=gl`) selects the
GL renderer instead. If the Metal library fails to load, the engine falls back
to GL with only a log line
(`! renderer: xrRender_METAL.dylib failed to load ... falling back to GL`), so
check the log when something looks off; `* renderer module: metal` confirms
which one is live.

The first launch compiles every shader and is slow; later launches load from
`appdata/shaders_cache_metal/`.

## What works

Verified in-game on `k00_marsh` (day, night and storm weather):

- World geometry, terrain texturing, grass, water, sky, fog, sun, sun shafts and
  cascade sun shadows (verified in clear daytime weather: blue sky, clouds,
  sunlit terrain, grass; the storm weather legitimately has no sun)
- Auto-exposure and bloom, stable while the camera moves
- Dynamic objects: NPCs, mutants, items, physics props, attached weapons
- First-person hands and weapons, aiming, tracers and hit sparks
- Local lights with shadows: flashlight, lamps, omni lights
- Rain, and other world-space fixed-function effects
- 2D UI, the scripted inventory (item icons), 2D PDA and the 3D in-hand PDA
- MetalFX spatial upscaling (`r_metalfx_scale`, video options → MetalFX upscaling)
- Hardware occlusion queries (MTLVisibilityResultBuffer) for lights and shadow
  casters, without per-frame stalls

## Known gaps

- **Anomaly post-processing chain is ported** (`mtl_rendertarget_phase_pp_extra.cpp`):
  SMAA (`r2_smaa`), DoF (`r2_dof_enable`), blur, gas-mask overlays
  (`r2_mask_control`/`r2_drops_control`), pp bloom (`r__bloom_thresh`/`weight`),
  LUT (`r2_lut`) and night vision (`r__nightvision`), wired into the combine
  pass before combine_2 like the R3 combine. In Anomaly 1.5.3 the pp_bloom,
  pp_lut, nightvision and post_processing shaders are stubs that return the
  image unchanged; the real effects are SMAA, DoF, blur and the gas-mask
  overlays. Scope lens and red-dot shaders are present but have not been
  checked in-game.
- **MetalFX is spatial only.** The HUD is upscaled with the scene. Temporal
  upscaling needs motion vectors and jitter, which the pipeline does not produce.
- The sun flare still draws with a placeholder pixel shader (the lens-flare
  gradient quad shows a hard-edged tinted wedge when the sun is in view).
- Lightning, particles, wallmarks and thermal/scope second-viewport effects have
  not been individually verified. Anomaly's `particles\*` l_shader aliases are
  deployed into `gamedata/shaders/r2/` from `engine/data/shader-overlay/r2-extra/`.
- Fixed in the current tree: the right-edge black band (transposed `Fmatrix`
  constants), the empty sun/shadow path (depth-compare sampler guard, shadow VS
  `w=1`, cascade clip-z remap, pass constant-table assignment), the
  storm-weather dark sky (data-correct), the `combine_1_nomsaa` DXC compile
  failure (`ssao.ps` inner `dir` shadowing), the missing `accum_sun.vs` (sun
  volume VS), the sun-shadow cascade slices (2D array `rt_smap_depth` with
  per-slice write/read views), the sky cube `POSITION.w` (sky2.vs), and the
  save-load crash (`xr_meet.script:592`): the client spawn order now sends the
  actor (ID 0) first, and `play_delayed_callbacks` is no longer an unresolved
  inline symbol.

## Settings

| Console variable | Meaning |
| --- | --- |
| `r_metalfx_scale` (0.5–1.0) | Internal render scale; below 1 the scene is upscaled with MetalFX. Applied at launch. |
| `g_3d_pda` | 3D in-hand PDA (Anomaly default: on). |
| `xr_show_stats` (0–2) | FPS / frame-time / memory overlay. |

`XR_METAL_SCALE=<f>` overrides `r_metalfx_scale` for a single run.

## How the port differs from D3D9

These are the conventions that caused most bugs; keep them in mind when
touching the backend.

- **Screen space is D3D-style** (v down). `u_compute_texgen_screen` uses the D3D
  offsets under `USE_METAL`.
- **Hardware shadow compare is explicit.** D3D9 compared implicitly when a depth
  texture was sampled; the MSL is patched to `depth2d` + `sample_compare`
  (`MtlPatchShadowDref` in `mtlShaderCompile.mm`). The sampler state's compare
  function must be mapped from D3D's 1..8 enum (`MtlMapCompare` in
  `mtl_device.mm`) — passing the raw value made Metal reject the sampler and
  every shadow tap read 0. The cascade shadow VS also needs `w=1` for the
  FLOAT3 POSITION decl (the shadow map now rasterizes real depths) and the
  cascade ortho emits GL-style clip z in [-1,1], so `shadow_direct_*.vs` is
  patched to remap z to [0,1] for Metal's depth range.
- **Pass constant tables are built by the Metal recorder.** The GL/DX9
  `r_Pass` path ends with `dest.constants = _CreateConstantTable(ctable)`; the
  Metal mirror `r_Pass_Metal` must do the same, otherwise every pass's PS
  constant block is empty and the accum-sun PS reads `Ldynamic_color = 0`.
- **Vertex inputs are typed.** SM3 treated every input as float. Integer inputs
  fed from normalized formats are rewritten to float in the translator; raw
  `SHORT`/`UBYTE` formats arrive unscaled, exactly as on D3D9.
- **Fixed-function passes** (`"null"` vertex shader) use
  `stub_notransform_t.vs`, which picks pixel-space or `m_WVP` per draw from the
  bound vertex declaration.
- **Array constants** record their full extent (`R_constant_load::extent`);
  only the first element used to be uploaded.
- **Script numbers → unsigned** go through `int64` in luabind so negative
  colours wrap as on x86 instead of saturating to 0 on ARM64.
- **Shadow-map cascades are a 2D array.** `rt_smap_depth` has one slice per sun
  cascade; `CRT::set_slice_write` / `set_slice_read` record the active slice and
  the Metal pass manager attaches / binds a 2D view of that slice
  (`MetalDevice::TextureSliceView`). Without it all three cascades overwrite
  slice 0 and the near/middle cascades sample the far cascade's depth.
- **Client spawn order.** `xrS_entities` is `std::unordered_map` on macOS
  (libc++ iterates in reverse insertion order, unlike MSVC's `stdext::hash_map`
  bucket order). `xrServer::SendConnectionData` now spawns the actor (ID 0)
  first so Anomaly's NPC `net_spawn` scripts see `db.actor`.

## Testing

The engine has a small command server for automated runs: launch with
`-nointro -renderer metal -mcp` and connect to `127.0.0.1:27846` (one client at
a time; read up to the first newline).

| Command | Effect |
| --- | --- |
| `state` | frame, fps, in-game flag, level |
| `exec <console command>` | run a console command |
| `lua <chunk>` | run Lua in the game's script VM and return the results |
| `key <name>` / `hold <name> <sec>` | key tap / hold (`337`/`338` = left/right mouse) |
| `mouse_move <dx> <dy>` | relative mouse motion |
| `screenshot <name>` | write `appdata/screenshots/<name>.jpg` |
| `quit` | exit |

Load a save with
`exec start server(<save name>/single/alife/load) client(localhost)`.
Mute with `exec snd_volume_eff 0` and `exec snd_volume_music 0` (do not use
`-nosound`).

When the window is hidden or the screen is locked, frames are rendered but not
presented and the loop sleeps 10 ms per frame, so fps numbers from background
runs are not representative.

### Debug switches

All are environment variables and off by default.

| Variable | Purpose |
| --- | --- |
| `XR_METAL_RTSTATS=<rt substr>` (+ `_PERIOD`) | Log min/mean/max of matching render targets. |
| `XR_METAL_RTDUMP=<dir>` | With `RTSTATS`, also write each target as a PPM. |
| `XR_METAL_RTTRACE=<rt substr>` | Log which shader pairs draw into matching targets. |
| `XR_METAL_VLDUMP=<pair substr>` | Dump the vertex layout built for a shader pair. |
| `XR_METAL_CBDUMP=<pair substr>` | Dump the constant values uploaded for a shader pair. |
| `XR_METAL_DRAWDIAG=1` | Enable the per-draw histogram/state probes. |
| `XR_P5_CONSTPS=<ps substr>` | Replace a pixel shader's output with solid red. |
| `XR_P5_SHADOW1`, `XR_P5_MAT1`, `XR_P5_LMAP1` | Neutralise the shadow / material / light-map term in light shaders. |
| `XR_P5_NOSHADOW`, `XR_P5_NOMATERIAL`, `XR_P5_NOLMAP`, `XR_P5_NOLUM`, `XR_P5_NOLIGHT` | Neutralise the whole shadow / material / light-map / luminance / light term in the accum-sun PS. |
| `XR_P5_FORCE_SUN=1` | Override the sun colour/direction when the weather has no sun (storm), for sun-path tests. |
| `XR_P5_POSTACC=1\|2` | 1: dump the post-accum RT after the sun pass; 2: also write it to `/tmp/rtdump/accum_post.rgba` (8-byte RGBA16F). |
| `XR_P5_ACCFILL=1`, `XR_P5_ACCSCALE=<f>`, `XR_P5_ACCOUT=<0\|1\|2>` | Fill the accum RT with a constant / scale its output / replace its output with a constant. |
| `XR_P5_ACCDUMP=<n>` | Dump the accum RT every `n` frames to `/tmp/rtdump/accum_post.rgba`. |
| `XR_P5_NOPP=1`, `XR_P5_NOBLOOM=1`, `XR_P5_NOLUM=1`, `XR_P5_NOSKY=1` | Skip post-processing / bloom / luminance / sky passes. |
| `XR_P5_SUNMASK=1`, `XR_P5_SUNMASK2=1`, `XR_P5_SUNMASK3=1` | Accum-sun PS output oracles (sun mask, cuboid mask, shadow mask). |
| `XR_P5_SKYZ=1`, `XR_P5_SKYZ2=1`, `XR_P5_SKYCONST=1` | Sky2 VS clip-z oracles and constant sky output. |
| `XR_P5_SKYDUMP=1`, `XR_P5_SKYTEX=<name>` | Dump the sky cubemap / log the sky texture binding. |
| `XR_P5_SUNMASK`, `XR_P5_SUNMASK2`, `XR_P5_SUNMASK3` | (see above) |
| `XR_P5_ACCDBG`, `XR_P5_ACCDBG2` | Log accum-sun CB values / PS output per frame. |
| `XR_P5_POSTACC=2` | (see above) |
| `XR_METAL_RAWX2=1` | Re-enable the old (incorrect) ×2 scaling of raw integer vertex attributes. |

`mtlRuntime.mm` and `mtlShaderCompile.mm` still contain many older one-off
probes from the bring-up (`XR_P5_*`, `p5`/`p6` log lines); they are inert unless
their variable is set, and are due for removal.

## Key files

- `src/LayersMetal/xrRenderMetal/mtlRuntime.mm` — pass manager, encoders, draw path
- `src/LayersMetal/xrRenderMetal/mtlShaderCompile.mm` — MSL patches, stage alignment
- `src/LayersMetal/mtl_dx9_translate.cpp` — DX9 HLSL → SM6 HLSL rewrites
- `src/LayersMetal/mtl_device.mm`, `mtlState.mm` — device, textures, state cache
- `src/LayersMetal/xrRenderPC_Metal/` — renderer backend (targets, sun, shader loading)
- `src/LayersOGL/xrRender_R2/`, `src/LayersOGL/xrRender/` — shared deferred renderer
- `data/shader-overlay/r2-extra/` — port-side shaders layered over the r2 tree
- `src/xrEngine/xr_mcp.cpp` — test command server
