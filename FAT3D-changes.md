# FAT3D: what it adds to ROLLER, and how it works

**FAT3D: Fatal Racing, tuned for modern PCs** is the RenacidaMods build of Fatal Racing (Gremlin, 1995). It's **built on [ROLLER](https://github.com/FatalDecomp/ROLLER) by FatalDecomp**, whose rebuild of the game made all of this possible. FAT3D only adds to it.

The aim: Fatal Racing as it might have looked with full 3D-card rendering of the late 1990s and early 2000s, at today's resolutions and refresh rates. The name comes from FAT3D.EXE, the game's own first 3D-card version (the 1996 3D Blaster patch).

Source: branch `renacida-mods` of https://github.com/RenacidaMods/FAT3D. One commit per change; most are behind a setting. Nothing here needs or ships game files: players use their own copy of Fatal Racing.

Last updated: 28/11/2026.

---

## Where the settings are

Press the backtick key (\`) in game for ROLLER's settings overlay. The look settings are under **Graphics**, and a **compact tuning panel** (a button at the top of the Graphics column) shows just the look sliders in a small, see-through, movable window. Settings save to `FATDATA\ROLLER.INI`.

All the lighting and effects below are **GPU renderer only**. The original software renderer is unchanged.

| Change | Setting (INI key) | Default |
| --- | --- | --- |
| HD texture packs | HD Textures (next race) (`HDTextures`) | On (from 0.1) |
| Texture dump for upscaling | Dump Textures as PNG | Off |
| Smooth textures | Texture filter (`TextureFilter`, `AnisotropyLevel`, `Trilinear`) | Anisotropic 16x with trilinear, from 0.1 (ROLLER: nearest pixel) |
| Render scale 4x, 5x and Screen | Render scale (`RenderScale`) | 1x |
| Ambient occlusion | Ambient occlusion (`AmbientOcclusion`, `AORadius`, `AOStrength`) | Off, radius 400, strength 100% |
| Sky gradient (with HD clouds only) | Sky gradient (`SkyGradient`) | 100% (0% = original flat sky) |
| Soft HD clouds | in the download (`hd_textures\gentex`, CC0 clouds), with HD Textures | |
| Sun shading | Sun shading (`SunShading`) | 60% |
| Real car shadows | Car shadows (`CarShadows`) | 60% darkness (0% = classic flat shadows) |
| Car shine | Car shine, Shine glint, Shine smoothing, Shine bevel, Shine darkness (`CarShine...`) | 100%, 400%, 100%, 25%, 55% |
| Cars darken in tunnels | always on with the GPU renderer | |
| Modern smoke and fire | Modern smoke and fire (`ModernSmokeFire`), needs anti-aliasing off | On |
| Modern font (menus and HUD) | Modern menu font and race HUD (`ModernMenuFont`) | On |
| HUD scale and map scale | HUD scale (`HUDScale`), Map scale (`HUDMapScale`) | 100% |
| Instant keyboard steering | Instant keyboard steering (`InstantKeyboardSteering`) | Off |
| Responsive engine sound | Responsive engine sound (`ResponsiveEngineSound`) | On |
| CD music from MP3 | music source "CD" | |
| Reset graphics | Reset graphics | restores all of the above |

---

## HD textures

**From 0.1:** HD Textures is on by default (tiles a player has no pack for keep the 1995 art), and the download carries five free cloud tiles in `hd_textures\gentex` (008 to 012): "Clouds with Transparency" by WickedInsignia (OpenGameArt, CC0), recoloured to sunlit white by `tools/make_cc0_clouds.py`; the source keeps them in `fat3d-release/hd_textures`. They aren't the game's art, so they can ship. `tools/package_fat3d.py` builds a release and packs the zip (the program as `FAT3D-HD.exe`, so it can't overwrite the original game's own FAT3D.EXE).

**What it does:** replaces the 1995 textures (64x64 tiles) with HD versions (256x256, 4x) from a texture pack, for track surfaces, walls, buildings, signs, cars, generic textures (clouds, smoke) and the menu and winner-screen pictures.

**How it works:**
- The GPU renderer already cuts every texture atlas into one GPU texture per 64x64 tile, with texture coordinates 0 to 1 per tile, so a bigger PNG can replace a tile with no other changes. Files are looked up as `hd_textures\<bank file name>\<tile>.png` next to the game folder.
- Cars have their own atlas per car design. The HD car loader builds that atlas from HD tiles at 4x, shares the sheet between cars of the same design, and pulls texture coordinates 2 HD texels in so filtering never reaches into the neighbouring tile (that showed as a square outline round the wheels).
- Car panels are drawn as a 4x4 grid instead of two triangles, so tapered panels (the Global's bonnet lettering) don't bend their texture along the diagonal.
- Loading uses several threads (PNG decoding was the slow part) and HD cars on the car-select screen get smooth filtering.
- HD cloud tiles use normal filtering, keep their alpha (every other HD tile's alpha is snapped to on or off at 50%, like palette index 0) and are drawn through the blend pipeline, so soft see-through edges fade smoothly.
- The winner screen's background and the menus load HD pictures from `hd_textures\menu`.

**Making a pack:** "Dump Textures as PNG" writes every tile the game loads to `hd_textures_dump`. `src\tools\hd_texture_sheet.py` stitches dumped tiles into sheets, drives Upscayl to upscale them, and cuts the result back into tiles (keeping the original's see-through border pixels clear). The pack itself is made from the game's copyrighted art, so it's never shared: each player makes their own from their own copy.

## Resolution

- **Render scale 4x and 5x** of the original 640x400, and **"Screen"**, which renders the main view at exactly the window's pixel size (1:1 at 4K).
- **Frame pacing** follows refresh-rate changes instead of keeping the first one it saw (moving the window between monitors or changing refresh rate no longer leaves it paced wrongly).

## Lighting and effects

All of these share **one sun** (`scene_render_gpu_sun_direction()`: towards (0.60, 0.45, 0.66) in world space, up = +Z), so shading, shadows and car highlights always agree.

**Ambient occlusion** (soft contact shadow where walls meet road, under barriers, in tunnels): a half-resolution pass rebuilds view-space positions from the depth buffer, samples a 16-point hemisphere with a non-repeating per-pixel rotation, then a depth-aware 4x4 blur multiplies it into the scene. Fixes along the way: an angle bias so the shallow folds between road sections on hills don't darken; a height test so small lips between track sections don't draw stripes; normals measured over three texels on smooth surfaces (depth precision far away); the radius capped at 6% of the screen width close to the camera; and whole-texel depth lookups, because the half-size pass sat exactly on depth-texel borders and rounding picked the left or right texel differently per column, which drew screen-fixed stripes. An "AO only view (debug)" shows what it picks up.

**Sky gradient:** the sky polygon is drawn by its own shader, which rebuilds each pixel's view ray from the inverse view-projection and blends from a pale horizon to a deeper zenith made from the track's own sky colour, so it follows the camera's pitch and roll. Fog still takes the sky over as before. Only with HD clouds: the original clouds' edges are painted to blend into the original flat sky, so without a texture pack (or with HD Textures off) the sky stays flat whatever the setting (19/11/2026).

**Soft clouds:** the five cloud tiles (gentex 8 to 12; each cloud picks one at random) are redrawn from the originals' shapes with real see-through edges (part of the texture pack, which each player makes from their own copy).

**Sun shading:** the world pixel shaders take the flat face normal from the screen-space change in world position, turn it towards the camera and light it half-Lambert from the sun, measured against flat ground: level surfaces keep their exact colour, faces turned away from the sun darken (about half at 100%), faces towards it brighten a little. Trees (camera-facing cut-outs), clouds, glass and shadows aren't shaded. Cars use their smoothed normals.

**Real car shadows:** each frame the car bodies are drawn from the sun's view into a 2048x2048 depth map (an orthographic box 12,000 units across, centred just ahead of the camera and snapped to whole texels so shadows don't shimmer). The world shaders project their own position into that view and darken where a car is nearer the sun, with soft edges from a 3x3 grid of 2x2 gathers, fading out at the edge of the map. Shadows fall over kerbs, banking and walls. Only cars cast, so the road never shadows itself. While on, the classic flat car shadows aren't drawn; 0% brings them back, and the game's shadows option still turns all car shadows off. Limit: cars more than about 9 car lengths from the view have no shadow.

**Car shine:** the car shader reflects a built-in environment (sky gradient, a dark block skyline on the horizon, darker ground) along the mirror direction, replacing part of the paint by Fresnel, so reflections slide across the panels as the car turns (the Screamer and Need for Speed II look). Details:
- Smoothing: per-corner normals averaged over neighbouring panels with cosine weights, so reflections flow round edges; a bevel strip along panel edges catches a rounded highlight.
- A sun highlight on the panels facing the sun (a half vector leaning towards the sun), because a true mirror glint only shows when looking towards the sun and read as back to front. Reflections dim on the side away from the sun.
- The underside (panels tipped more than about 9 degrees towards the ground) fades out, and the reflected ground can only darken the paint.
- The sun reaches the car shader already in the car's own coordinates (rebuilding it in the shader mirrored it on mirrored track sections).
- Menu and winner-screen cars get the same shine.

**Cars darken in tunnels:** a car under a covered section dims by 45%, easing in over about a quarter of a second and brightening almost at once on the way out. A section counts as covered if it has a **roof** (the rule the track drawing uses: a roof colour set and walls on both sides) or is a **tube**, where the left and right upper outer walls lean in until their tops meet over the road (track 2's second corner, track 3's tube, the start of track 8). Checked against the data of six tracks.

**Soft contact shadow under menu cars** on the car-select and winner screens.

**Modern smoke and fire:** the smoke and fire puffs are drawn by a procedural shader instead of their 1995 tiles. The game still decides where each puff is, how big and how old; the generic texture bank tile it picks says what the puff is (13 to 20 an explosion as it ages, 4 to 7 flames, 21 to 23 smoke, 0 a thin wisp; a damaged car's flames are streaks from the car to where the flame is heading, drawn with the hot base at the car and ragged, flickering tongues whose tips break up), and that goes to the shader in the quad colour (kind, age, a steady per-slot seed) with a modern flag on the quad. The shader shapes four octaves of 3D value noise into a billowing fireball, rising flames or a slowly churning grey cloud, with a colour ramp from white-hot through yellow and orange to soot as the puff cools, animated by real time (36 steps a second in GPU snapshots, so they repeat exactly). Fire covers most of what is behind it and adds a little light on top (premultiplied alpha), with a faint glow round fresh explosions; smoke covers. **Soft particles:** the puffs draw after the depth copy and the signs, with no hardware depth test: the shader reads the scene depth and fades the puff where the scene comes close in front of it, so the road no longer cuts explosions off in a straight line. Drawn after the signs because many trackside trees are signs, which don't write depth and painted over fireballs in front of them; the rarer case of a sign in front of a puff now gets covered instead. It needs the depth copy, so with anti-aliasing on, in the rear-view mirror and in editor or parity readback the puffs keep their tiles (27/11/2026).

## HUD and menus

- **HUD scale:** each HUD piece shrinks towards its own corner or edge (40 to 100%). Zoom messages (FINAL LAP, PIT WORK, laps to go) and the pause menus draw on their own unscaled layer, and the track map is drawn as one piece with its own scale towards the bottom-left, so nothing jumps around.
- **Destroyed cars fade out (GPU renderer):** a car with no health left is drawn darker and darker while it burns, and when the race respawns it elsewhere or takes it out, its fire and smoke no longer vanish in one frame: they stay where it was, keep drifting and growing as the game moves them, and fade to nothing over 1.5 seconds. Drawing only: the race, its random numbers, replays and network races are unchanged. Timed in game ticks, so pausing holds it. Not in split screen (its particles are drawn the 1995 way).
- **Faster at long draw distance:** with Draw distance turned up, the GPU renderer now skips track pieces that are wholly off screen before doing their texture and UV work (ROLLER only skipped those three screen widths past the edge). At 4K and 100% draw distance this saves about 1.4 to 1.8 ms of CPU time a frame, with the same picture.
- **Results tables, 3D cars and a new skull:** on the same screens (same setting), the small car pictures are drawn as each car's own 3D model (with the texture pack's paint when there is one) in the picture's place and at its angle: exactly side on, nose to the right, a little from above. The skull and crossbones is redrawn as a cleaner, more realistic skull (wide and square like the 1995 one) over crossed bones (drawn from shapes, no outside artwork), in the 1995 icon's own colours so it fades with the screen like the letters. The race HUD's kill skulls (bottom right, one per kill, or a skull and a number from 9) use the same modern skull, with the modern race HUD.
- **Results screens, more modern font:** the painted titles (RACE RESULTS, CHAMPIONSHIP, TEAM TABLE, LAP RECORDS, TIME TRIALS; tabtext.bm) are drawn in [Oswald](https://github.com/googlefonts/OswaldFont) Regular, stretched to the 1995 letters, on the screen's own background (the title block is skipped; its painted background matches the screen's). Regular, because stretching the narrow Oswald to the wide 1995 letters thickens its strokes: SemiBold and Bold came out too heavy. The narrow Martian Mono letters (menus, results tables, the HUD's tiny text) draw I as a plain upright: Martian Mono's slab-serif I looked wrong squeezed into the 1995 font's narrow I. The results backgrounds' damaged last column (stray specks in the 1995 art, a dotted line down the right edge once scaled up) is drawn as a copy of the column beside it.
- **Fix: scrambled textures at high resolution (GPU, Vulkan):** with no texture pack, track 1 (the biggest tile bank, about 740 small textures) came out scrambled from about 1700 pixels wide, cars and all, with ambient occlusion on. Cause: SDL_CreateGPUTexture submits a small command buffer of its own, and on Vulkan any submit can run SDL's memory defragmentation, which moves textures to new memory while a frame still being recorded keeps using the old ones (libsdl-org/SDL#16685; SDL's fix #16784 for the layout part is in 3.4.22, not the 3.2 series used here, and on its own didn't cure the picture). Ambient occlusion created its working texture part-way through a frame. Now every texture a frame needs (ambient occlusion's, the HUD layer's and the HUD scale layers') is made before the frame records any drawing (`prepare_frame_textures` in scene_render_gpu.c, `ssao_prepare`). Tested: track 1 clean at 1600, 1920 and 2560 wide, the Vulkan validation error VUID-vkCmdDraw-None-09600 gone. Other mid-frame texture creation (mirrors and split-screen views draw before it) is still possible in rare cases; turning SDL's defragmentation off also cured it in a test build.
- **Modern race HUD** (same setting, GPU renderer): the race panel and the HUD's letters are drawn sharp at the screen's resolution, in the styles of the font mock-ups: POS and the big position and lap digits in [Teko](https://github.com/google/fonts/tree/main/ofl/teko) (red; chrome with a black outline), LAP, GEAR, the gear number, mph and km/h in [Big Shoulders Display](https://github.com/google/fonts/tree/main/ofl/bigshouldersdisplay), the speed in [Anton](https://github.com/google/fonts/tree/main/ofl/anton), the zooming messages (FINAL LAP and the like) in [Oswald](https://github.com/googlefonts/OswaldFont) SemiBold, chrome with a thick outline, the small HUD text (PRESS A KEY TO PLAY, the pause menus) in [Saira Extra Condensed](https://github.com/google/fonts/tree/main/ofl/sairaextracondensed) ExtraBold, using its lower-case y as Y because the 1995 font's Y has that shape, and the tiny text (the position list, lap times) in Martian Mono (all SIL Open Font License 1.1; licences in `tools/fonts`). The small and tiny letters are fitted by their white face, so each fills the 1995 letter (they are wide and nearly touch, as in 1995; the small ones 4% wider on each side, since their soft edges otherwise measure slimmer than the hard-edged originals), and their black outline is drawn by the game the same thickness all round (one 1995 pixel for the small text, half for the tiny text, which also keeps its black cells), because a baked outline would thicken at the sides when the letters are stretched. How: the 1995 code still draws the HUD into its 8-bit layer, but the routines that put the panel pictures and the HUD letters there ask `hud_hd.c` first; it lists each glyph it takes and leaves its pixels out (keeping the tiny text's black cells, the bars round POS and the dial's black band under GEAR). The GPU scene renderer then draws each listed glyph from a baked atlas (`tools/make_hud_font.py`, `hud_font_hd.h`, fills and outlines baked in) with a small shader (`game_hudtext_pixel.hlsl`, tinted for recoloured text), stretched to the 1995 glyph's own ink box and mapped through the same transform as the HUD layer, so HUD scale, widescreen and split screen keep their layout (HUD scale still sees the left-out glyphs when it finds the HUD's pieces). Not covered: the car name tags drawn by the GPU renderer, mirrored text, and the dial's painted numbers and words other than GEAR. The software renderer keeps the 1995 HUD.
- **Modern menu font:** the menus' 1995 bitmap letters are replaced by sharp, smooth-edged [Martian Mono](https://github.com/evilmartians/mono) (SIL Open Font License 1.1; licence in `tools/fonts/martianmono/OFL.txt`), drawn at the screen's own resolution. Nothing moves: the plain menu font (lists, names, tables) puts each new letter on the old one's baseline, capital height and spacing, centred on the old letter's ink and squeezed only if wider than its block, so every line keeps its length and alignment. The big outlined font (headings and options) is proportional, so its lines are laid out whole: evenly spaced letters in a wider, bolder Martian Mono with a black outline, aligned like the original line and squeezed only if longer. Only letters, digits and plain punctuation change; accented letters and the symbols some codes hold keep their 1995 glyphs, and zero uses the letter O (the original zero is plain; Martian Mono's has a dot). The letters are baked into an atlas inside the program by `tools/make_menu_font.py` (three sets: narrow core, wide core, wide outline; white with soft alpha, tinted with the text colour by a soft-edge mode of the menu shader). The screens drawn as one 640x400 picture (race results, championship and team tables, lap records, time trials, the race round-up and championship-over messages) get it too: while such a screen draws its picture, `front_text` lists the letters the modern font replaces instead of drawing them (`picture_text.c`), and the picture is shown through the GPU menu renderer with those letters drawn sharp on top. Their list font (font2) is placed letter by letter as in the menus; their big condensed fonts (font4, font5) are laid out a line at a time in a bold narrow Martian Mono (weight 700, width 75; a fourth set in the atlas), in each letter's own colour. GPU menus only, with the CRT filter off: the software renderer keeps the 1995 letters, and so does a picture screen under the CRT filter. Not yet changed: the in-race HUD and the painted titles.
- **Winner screen** is drawn by the GPU menu renderer (HD car, shine, HD background) instead of the 640x400 software screen.
- Alt, Ctrl or Shift on their own no longer skip the intro or winner screen (Alt+Print Screen used to).

## Controls

- **Instant keyboard steering:** keys give full lock at once and centre on release, like a gamepad stick (the original ramps up over 0.36 seconds).

## Sound

- **Responsive engine sound:** the engine pitch follows the RPM ratio, and with the throttle held that comes from engine power, not from how fast the car is going, falling at most 0.03 a tick. So after hitting a wall or a car, the speed dropped at once but the engine kept screaming at full revs while the car clawed its speed back (2 a tick); the same in V1.0 and V2.0. Now each car's speed is noted once a tick; a drop of more than 8 in one tick (normal braking is capped at 6) marks a crash, and until the car's real speed in its gear catches up with the revs, the pitch follows that speed. Sound only: the physics never see it. Off in replays, which store speed packed with status bits (27/11/2026).
- **CD music from MP3:** `audio\track02.mp3` onwards play as the CD soundtrack (streamed with the public-domain dr_mp3 decoder), for players whose disc image has no audio tracks.
- **Audio crash fix:** SDL 3.2.22 left a stale link in its device list when Windows switched the default sound output, so closing a sound stream later crashed (the same crash as ROLLER issue 307). FAT3D builds against https://github.com/RenacidaMods/SDL branch `renacida-audio-fix`: the SDL ROLLER pins, plus SDL main's three-line fix.

## Other fixes

- Without a texture pack, the original clouds were drawn with the buildings and sun-shaded into dark blobs (players with a pack never saw it: HD clouds take the unshaded see-through pass). They now draw unshaded, after the shaded passes. Found with GPU snapshots, 19/11/2026.
- **Soft cloud edges:** the HD loader snapped every HD tile's alpha to fully on or off at 50%, so the soft HD clouds were drawn as hard cut-outs. The sky cloud tiles (gentex 8 to 12) now keep their alpha; everything else is still snapped (19/11/2026).
- **Draw order of signs and trees:** to save draw calls, the GPU renderer grouped each kind of surface by texture. That's safe for surfaces that write depth, but trees and signs don't, so where two overlap the one drawn last ends up in front. Grouping them by texture drew a row of arrow signs round a bend in the wrong order, and far trees over nearer billboards. Trees and signs now keep the game's back-to-front order. Same grouping in ROLLER (FatalDecomp), so a candidate for upstream (19/11/2026).
- **Name tags behind trees and signs:** with Signs on top, signs (some of the trackside trees are signs too) draw last of all, after the name tags, and painted over them. Name tags now draw after the signs, still hidden by walls and cars in front of them (19/11/2026).
- **Cup-win fireworks:** the fireworks screen is drawn wholly on the HUD layer with no 3D scene, so HUD scale shrank it into a small box in the middle, with the last race frame's sky and ground round it. While it shows, the HUD is now drawn unscaled (like the pause menus) on black (22/11/2026).
- **All 26 cheats on every disc:** the game reads its cheat words from PASSWORD.INI. The V1.0 disc's file stops after DUEL, so the cheats the V2.0 patch added (MRFROSTY, MR ZOOM, TACHYONS, YOTARACE, TINYTOTS, WARPGATE, FREAKY, PROCESS, CLONES) could never be typed, though ROLLER has all their effects. Missing places are now filled from a built-in list in the same order, which also covers a missing PASSWORD.INI (before, the cheat check then read past the end of its list). FREAKY needs CHEATPAL.PAL, which V1.0 doesn't have either: it's the normal palette with every value flipped (63 - x, checked byte for byte), so it's now built from PALETTE.PAL when missing (23/11/2026).
- **Smoke and fire in depth order:** smoke and flame puffs are screen-space quads that are depth-tested but don't write depth, queued car by car and then in each car's spray-slot order, so a farther puff queued later painted over a nearer one (smoke in front of an explosion's flames). The software renderer depth-sorts them; the GPU renderer now sorts each frame's puffs farthest first before drawing (stable, by mean depth). Screen overlays at depth 0 (view and mirror composites, the pause darken) and the name tags keep their place. Same in ROLLER (FatalDecomp), so a candidate for upstream. With the 1995 puffs, flames can still look cut off flat at the bottom, where the road in front of the puff's single depth hides its lower half; Modern smoke and fire fades them instead (27/11/2026).
- Bank 18 particle textures were never freed.
- The GPU renderer now honours the shadows option for car shadows.
- Snapshot test runs never save FATAL.INI or ROLLER.INI.

## Tools (in the code)

- `src\tools\hd_texture_sheet.py`: dump, stitch, upscale with Upscayl, cut back.
- The "Dump Textures as PNG" option.
- **GPU snapshots:** `--snapshot REPLAY.GSS --frames N,M --out DIR --snapshot-gpu vulkan|direct3d12 --snapshot-size 3840x2160 --snapshot-look ini|nopack|stock` renders replay frames through the GPU renderer with no window and saves them as PNGs, without the HUD. `ini` uses the player's ROLLER.INI look; `nopack` the same without HD textures (what a player sees before making a pack); `stock` is ROLLER's own GPU renderer, with HD textures, ambient occlusion, sky gradient, sun shading, real car shadows, car shine and tunnel darkening off (the player's texture filter and anti-aliasing stay, so a pair differs only by FAT3D's changes). For before-and-after screenshots, and for checking the GPU look headlessly. Settings are never saved. Editor and parity readbacks still skip the FAT3D look, so their outputs never change.
- **HUD in GPU snapshots:** `--snapshot-hud` keeps the race HUD in `--snapshot-gpu` pictures (normally left out) and draws the race panel during replays too, so the HUD can be checked headlessly, for example `--snapshot intro1.gss --snapshot-gpu vulkan --snapshot-hud`.
- **GPU menu snapshots:** the same `--snapshot-gpu` options work with menu scenes (`--snapshot-scene menu-main|menu-select-car|menu-select-track|menu-select-type|menu-select-players|menu-configure`): the GPU menu renderer draws into an offscreen texture of the snapshot size, with no fades, and the frames asked for are read back as PNGs. Screens drawn as one 640x400 picture (race results, championship tables and the like) are shown the same way, through the GPU menu renderer, in the screen's own palette (`race-result`, `championship-standings`, `lap-records`, `time-trials`, `championship-over`; the one-frame ones need `--frames 1`). `--snapshot-look oldfont` is the player's look with the 1995 menu font, for before-and-after pictures; `stock` also switches the modern menu font off.

---

## Notes for anyone offering parts upstream

- `scene_render_gpu.c` is part of the track editor's `roller-core` library but reads `g_bDumpTexturesPNG` and `g_bHDTextures` from `roller.c`, which the editor doesn't link. Pass them in through setters first.
- Shaders: the headers store each shader as a byte array plus a separate `_size` constant; update both. Direct3D 12 needs each vertex and pixel shader pair compiled by the same shadercross (current builds pack SV_Position last); all scene shaders were rebuilt together on 27/10/2026.
- Readbacks that keep the exact output push the flat-sky uniforms to the sky pipeline, which FAT3D's sky gradient shader replaces, so a readback that draws the sky gets a wrong colour (pure green). The parity tests pass, but fix this before offering the sky gradient upstream.
- Good first pull requests: the shadows-option fix, the SDL audio fix, MP3 music. Link https://github.com/FatalDecomp/ROLLER/discussions/311 from any of them.
