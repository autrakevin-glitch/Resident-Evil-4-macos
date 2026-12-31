# Native Metal renderer: design

Status: playable, still being tested. Chosen in F10 > Display > Graphics API (`graphics_api = "metal-native"`) or with
`NJ_GRAPHICS=metal-native`, which wins over the setting. OpenGL stays the default and is used if this one cannot start;
the older way, OpenGL translated to Metal by ANGLE, was removed on 31/12/2026 (a saved `metal` now means this one).

Base: Metal 3 (every Apple silicon Mac). Metal 4 (macOS 26 or later) is optional, checked at run time.

## 1. Where it plugs in

The rest of the game knows the renderer through very little, which makes a second one possible:

| Piece | Today (OpenGL) | Native Metal |
|---|---|---|
| Game picture | `FrameRenderer::draw_frame(list of GxOp)` | same interface, `metal_native::make_renderer()` (done) |
| Window and present | SDL GL context, `present_image` | `metal_native::begin / imgui / present` (done) |
| Menus | ImGui GL backend | `ui_gpu`, which picks the backend (done) |
| Textures | `texture_cache_gl.cpp` | decoding shared, upload and eviction behind a small interface |
| Shaders | `build_tev_program` gives GLSL | same generator, second output language |

`GxOp` parsing, frame interpolation, input, audio and texture decoding do not change.

What the renderer needs inside:

- **Buffers.** Shared memory (no copies on Apple silicon). A ring for each picture's vertices and uniforms, split per
  picture in flight (3); the resident store of repeated geometry keeps its present logic, with "the GPU is done" given by
  the command buffer's completion instead of GL fences.
- **Textures.** RGBA8 with mip levels, the EFB copies, their high-resolution twins, movie pictures, HD textures. The cache
  (hashes, budget, eviction) must be shared, not duplicated: its GL calls move behind create / upload / drop.
- **EFB.** RGBA8 colour + 32-bit float depth at 640x480 x scale. Depth is float because Apple GPUs have no 24-bit format;
  the shader already works in 24-bit integers for fog and depth copies, so the rounding rule has to be checked there.
- **Present.** Area average in linear light, 16:9 crop, movies: one small pipeline each.

## 2. State to pipeline

| GX | Metal |
|---|---|
| depth test, function, write (BP 0x40) | `MTLDepthStencilState`, small table made once |
| blend, subtract, colour and alpha masks (BP 0x41-0x43) | part of the pipeline |
| constant destination alpha | `setBlendColor` |
| cull (GEN_MODE), viewport, depth range, scissor | encoder calls |
| depth clamp for perspective draws | `setDepthClipMode` |
| shader (TEV, texgen, alpha test, fog...) | part of the pipeline |

Pipeline key = existing shader hash + blend and mask bits. Logic operations have no Metal equivalent in public API; the
GL renderer already maps the ones the game uses to blending or subtraction, and the same mapping is kept.

Differences that must be handled, each a likely source of a wrong picture:

- Clip depth is [0, w], not [-w, w]: the projection gets one extra step, and the two clip distances are adapted.
- Texture and window origin is top-left: EFB copies, scissor, viewport and front-face order all change together.
- `mod` rounds down in GLSL and `fmod` rounds toward zero in Metal: the generator must emit its own function.
- Shader output must be `invariant`, so that a surface drawn twice gives the same depth.

## 3. TEV shaders to MSL

The generator writes text, so it gets a small dialect layer (types, texture sampling, `discard`, `mod`, fragment position,
inputs and outputs) and gives either GLSL or MSL from the same code. Two separate generators would drift apart. The GLSL
output must stay byte for byte the same; a test over recorded states checks that.

Uniforms become one structure with the layout of the present block, 256-byte aligned in the ring. Only the parts that
changed are written again.

## 4. Pipelines without stutter

1. Compile on other threads. The host loop waits for a pipeline up to 8 ms per picture, without that limit while a room loads
   (as OpenGL does) or when four or more are missing at once; what is still not ready is skipped.
2. Remember every pipeline met in `metal_pipelines.bin`.
3. A second list comes with the port, inside the program: `metal_effects.zst`, 1,209 pipelines of 582 programs in 15 KB, made by
   `tools/make_effects_list.py` from recordings, from games played and from a visit of 112 of the 127 rooms without a window. It only holds
   the text that `tev_shader_gen.cpp` writes and how to blend. After a change of the generator it must be made again: until then it is
   useless, not wrong.
4. Both are made at launch, from the opening of the window on, by several threads. If more than about half a second is left when the launcher
   ends, a screen shows the progress (`wait_for_shaders` in main.cpp); Space, a click or a button of the pad skips it, and the rest is made
   behind the game by three threads of low priority.
5. The compiled result is kept by macOS, which makes it again after an update of the system. An `MTLBinaryArchive` would only repeat
   that, so there is none. A damaged list is cut where the damage begins (each text is checked against its hash).

| M1, 8 GB | nothing compiled | later launches |
|---|---|---|
| the two lists, ready after | 12.5 s | 0.04 s |

| slowest picture on entering a room, nothing compiled, without a window | without the list | with it |
|---|---|---|
| r101 | 329 ms | under 20 ms |
| r205 | 1,091 ms | under 20 ms |
| r303 | 798 ms | under 20 ms |
| r308 | 532 ms | under 20 ms |

These four rooms are in the list. What a real game asks for beyond it is made when it appears, as before: of the 288 pipelines of one
player, a list made without that player had 266. Reading a room from the disc is not covered.

Measured from the start to the first scene: 28,502 draws skipped with nothing on disk before the rule of the four, 234 with
it, none once the list exists. `NJ_METAL_COLD=<word never used>` gives the first day again; `NJ_METALPRE=0` ignores the list.

Colours are compiled with `MTLMathModeRelaxed`: the safe mode cost 40 % of the GPU time for the same picture. Positions keep
the safe mode and `preserveInvariance`.

## 5. Passes, EFB copies and peeks

Apple GPUs draw in tiles: every change of target costs a store and a load of the whole EFB. The game copies the EFB several
times per picture, so this is where most of the gain or loss will be decided.

- The list of `GxOp` is read once before encoding, to know which copies are really used and where passes can be joined.
- A clear that follows a copy becomes the load action of the next pass when it covers everything; otherwise a drawn quad.
- Copies with a half reduction or a format swizzle use a render pass; plain copies use a blit.
- Peeks keep the present rule: answered from the previous picture, never waiting for the GPU. A blit to a shared buffer
  read when the command buffer completes.

## 6. Metal 4

F10 > Display > Graphics API > **Metal 4 (test)**, or `NJ_GRAPHICS=metal4`. Offered only where macOS is 26 or later and the
GPU supports it; if it cannot start, Metal 3 is used. It is the same renderer: only the way the work reaches the GPU changes
(`MTL4CommandQueue`, command allocators, argument tables, residency sets).

Measured on an M1 with 8 GB, macOS 27, 4x, HD textures, forest with fast turns (about 13,600 draws), two runs of each:

| | pictures on time | CPU per picture | GPU per picture | memory |
|---|---|---|---|---|
| Metal 3 | 99.43 %, 99.43 % | 3.69, 3.72 ms | 8.17, 8.15 ms | 373, 375 MB |
| Metal 4 | 99.35 %, 99.25 % | 3.82, 3.73 ms | 8.01, 8.07 ms | 386, 386 MB |

The same within the noise, and the same picture in nine recordings (at most 75 pixels apart, as between two runs of one of
them). So Metal 3 stays the default. What could still give something, not done: *unspecialized* pipeline states of
`MTL4Compiler`, for fewer compilations, and `MTL4Archive`.

## 7. Comparing with OpenGL

    tools/compare_renderers.py --replay <build>/runtime/FifoReplay [--env NJ_IRES=3] recording.dff...

`F11` in the game (or `NJ_TEST_RECORD=<seconds>`) records 6 pictures in the writing folder; `FifoReplay` draws them with the
renderer named in `NJ_GRAPHICS`, without a window, and the script gives, for each picture: share of pixels whose difference is
above 2/255 and 16/255, largest and mean difference, and the worst 16x16 tile. It also writes A, B and the difference (x8).

Measured, forest before the village, 17,480 draws:

| against OpenGL | > 2 | > 16 | largest | mean | worst tile |
|---|---|---|---|---|---|
| OpenGL again | 0.001 % | 0 | 5 | 0.0000 | 0.02 |
| native, x1 | 0.113 % | 0.005 % | 49 | 0.015 | 0.41 |
| native, x3 | 0.022 % | 0 | 9 | 0.010 | 0.18 |
| through ANGLE (removed since), x1 | 27.7 % | 5.1 % | 93 | 3.08 | not measured |

Default limits: 0.5 %, 0.05 %, mean 0.3 (at x3 the copies round by one step over half of the picture), tile 2. Lighting off, unfiltered textures or the last 10 draws missing are all
reported. ANGLE is far because it has no texture LOD bias: with `NJ_METAL_NOBIAS=1` the native picture matches it (0.045 %).

- A recording only proves what it shows: in the forest the EFB copies do not change the picture. `NJ_METAL_NOCOPY=1` leaves them
  out, to know which recordings do. A build with `NJ_DEVTOOLS` records rooms alone: `tour.txt` and `NJ_TOUR_RECORD=1`.
- 15 rooms of the village, lake and castle, the inventory and walking: worst 0.134 % above 2 at x1, 0.029 % at x3. 11 rooms change
  completely without the copies. The exception is r10a (0.36 % and 1.1 %): planks of the pier at the same depth, where OpenGL and
  ANGLE do not agree with each other either.
- No recording uses depth copies or copies read as palette indices: tested with the registers of three recordings changed.
- In-between pictures (`NJ_FI_TEST=1 NJ_REPLAY_INTERP=60`), walking and turning: up to 0.135 % above 2.
- Recordings contain game data: they stay on the player's machine and are never committed.
- Island (r303, r308, r31b) and the cutscene that opens r300: worst 0.004 % above 2. Still to record: scope.
- For the finished window with its menus, `NJ_WINDOW_SHOT=<prefix>` writes the same view from every backend.
- Speed is measured in the game on the same places: share of pictures on time, 95th percentile, GPU and CPU time.

## 8. Order

1. **Window, present, menus.** Done.
2. **Comparison tool**: renderer choice in `FifoReplay`, script, first recordings. Done.
3. **Geometry and simple shaders**: vertices, projection, depth, blend, MSL output, textures. Title screen and a room. Done
   (`renderer_metal.mm`, `metal_textures.mm`, `tev_msl.cpp`).
4. **EFB copies, clears, peeks.** Done; scope not seen in a real scene yet, nor any copy of depth.
5. **Full picture**: movies, menu background, 60 FPS interpolation done. A movie written by the processor (debug disc) has
   not been tried. HD textures still to check.
6. **Pipelines on disk** and measures against OpenGL: done. Joined passes: to do.
7. **Metal 4** (done, optional): no faster on an M1, see section 6.
8. Entry in the settings menu. Done; it is not the default.

## Trying it

    NJ_GRAPHICS=metal-native ./Nightjar

Test switches: `NJ_METAL_FAIL=1` (NJ_DEVTOOLS builds; forces the return to OpenGL), `NJ_TEST_MENU=<seconds>` (opens the F10 menu alone),
`NJ_WINDOW_SHOT` / `NJ_WINDOW_SHOT_EVERY`, and `MTL_DEBUG_LAYER=1` (Apple's API checks). Every 5 seconds the log has a
`[METAL-N]` line: pictures shown on time, late ones, gap between pictures, GPU time and errors; `not_shown` grows while the
window is behind others (`covered=1`), which is normal. `[METAL-R]` is the game's picture: draws, batches, CPU and GPU time,
pipelines, draws skipped while one compiles, time waited for them, EFB copies and depth reads.
