# Building the Dovakarn fork of Community Shaders

This is Community Shaders 1.8.3 by the Community Shaders team
(https://github.com/community-shaders/skyrim-community-shaders, GPL-3.0) with main-thread performance changes
listed in `DOVAKARN_CHANGES.txt`. Only `CommunityShaders.dll` differs from the official 1.8.3 release; the shaders and
feature files are the official ones, except Screen-Space Shadows' shaders (its distance fade, 2026-10-25).

1. Visual Studio 2026 (18) with the C++ workload, CMake 4.2 or later, and vcpkg (`VCPKG_ROOT` set).
2. `git submodule update --init --recursive`
3. `cmake -S . --preset=Dovakarn` then `cmake --build --preset=Dovakarn`
   (`CMakeUserPresets.json`: the official `ALL` preset, without packaging or deployment, building the DLL only).
4. Output: `build/Dovakarn/Release/CommunityShaders.dll` (+ `.pdb`).

Switches for each change: `Data/SKSE/Plugins/CommunityShaders_Dovakarn.ini`, see `src/DovakarnPerf.h` ([Perf]) and
`src/DovakarnUpscale.h` ([Upscale], dynamic resolution, when DLSS waits) and `src/Dovakarn/CardWatchGame.h` ([Card], a reset graphics card).

## Feature files Dovakarn serves (2026-10-24)

Besides the DLL, Dovakarn's server hands its players seven features from this fork's `features` folder, at the same
commit as the DLL, so the shaders always match the plugin that compiles them: Wetness Effects, Skylighting, Terrain
Blending, Terrain Variation, Screen Space GI and Upscaling (2026-12-19; since 2026-12-23 with NVIDIA's DLSS files, without
Reflex's and without the FidelityFX folder) unchanged, and Screen-Space Shadows with Dovakarn's distance fade
(2026-10-25, DOVAKARN_CHANGES.txt; its constant buffer must match this DLL's). `powershell -File tools\dovakarn-features.ps1 -Out <folder>`
copies each one's `Shaders\Features\<Name>.ini` and shader folder into `<folder>\Shaders`; Dovakarn copies them into
its server's player-settings folder. Not served: Terrain Helper (needs its own plugin, TerrainHelper.esp) and
Exponential Height Fog (unreleased in 1.8.3: off by default, with no tuned look).

Wind (2026-12-23) is served too. The same script copies `Wind.ini` and `Wind\Wind.hlsli` from `features/Wind`, and this fork's own
`RunGrass.hlsl`, `Lighting.hlsl` and `Utility.hlsl` from `package/Shaders` as `RunGrassWind.hlsl`, `LightingWind.hlsl` and
`UtilityWind.hlsl`: the DLL compiles the vertex shaders with wind from those and everything else from the official files, which stay as
they are, age included (a shader file newer than a player's compiled shaders has all of its shaders compiled again).
`python tools/wind/compile.py --base <commit before it>` compiles every shader it touches, off and on;
`python tools/wind/wind-test.py --out <folder>` tests its maths and draws pictures of it without the game.
`python tools/wind/depth-match.py` runs the leaves' depth shader and lit shader, with the switches the DLL itself gives them, and fails on
one bit of difference: run it after every change of the wind (one bit off, and the leaves are white shapes in the game).
`python tools/wind/cloth-test.py` tests what the gusts do to cloth (`src/Dovakarn/ClothWind.h`) without the game. The Bullet headers that
`ClothWindFsmp.cpp` needs are in `extern/bullet3-headers`; nothing has to be installed for them.

The look (2026-12-23) is served in the same way: `Look.ini`, `Look\Look.hlsli`, `Look\Clouds.hlsli`, `Look\SharpenCS.hlsl` and `Look\FliesCS.hlsl` from `features/Look`, and `ISHDR`,
`ISSAOComposite`, `ISTemporalAA`, `Sky`, `Lighting`, `RunGrass` and `Effect` from `package/Shaders`, each as `<name>Look.hlsl`. If one of them is
missing the look stays off and the log says which.
`python tools/look/look-test.py` runs those shaders without the game: nothing changes inside 12,000 units in any weather, off is off, and so on.
`python tools/look/compile.py --cache <a game's Data/ShaderCache>` compiles every shader it touches and counts what a player has to compile.
`python tools/look/look-picture.py <plan.json> <folder>` puts a screenshot through the last passes, today's and ours, and saves both.

The light round the sun (2026-12-23) goes with the look: its seven files lie in `features/Look/Shaders/Sunlight` and are copied as `Shaders\Sunlight\*`,
and `ISHDRLook.hlsl` puts it on. If one of the seven is missing it stays off and the log says so. After a change of `Sunlight.hlsli` or of the
`SUNLIGHT` block in `ISHDR.hlsl` raise `DovakarnSunlight::kShaderRevision` (`src/Dovakarn/Sunlight.h`); the compute shaders need nothing. Test:
`python tools/sunlight/sunlight-test.py` (`--cost` for the card's time, `--cost Radeon` for another card of the PC by its name), pictures: `python tools/sunlight/sunlight-picture.py <folder> <scene>...`.

What FSR is told (2026-12-23): `Look\FliesCS.hlsl` finds embers and flames for it (`src/Dovakarn/Flies.h`). Without that file FSR draws as Community Shaders does it
and the log says so. `python tools/dovakarn-tests/fsr.py` tests it on Windows' software card, with planted faults.

AMD's own upscaler (2026-12-23, `[Upscale] Fsr4=1`, off without that line; since 2026-12-25 only on a Radeon that has FSR 4, `Fsr4=2` for any card): needs `amd_fidelityfx_upscaler_dx12.dll` and `amd_fidelityfx_loader_dx12.dll` from AMD's FidelityFX SDK
2.4.0 (github.com/GPUOpen-LibrariesAndSDKs/FidelityFX-SDK, MIT) in `Data\Shaders\Upscaling\FSR4`. They are not in this source; Dovakarn's server hands them, unchanged, to PCs with a Radeon.
`python tools/dovakarn-tests/fsr12.py` tests the way there and back without them (`CARD=RTX` or `CARD=Radeon` in front: on that card of the PC).

The far lamps (2026-12-24) are two more shaders in that folder and one small file for each outside world, `Data\textures\dovakarn\farshade\<World>.lamps`,
0.5 MB in all, the same for every graphics preset. They are read out of the load order as it stands, not out of the distant views: make them again whenever a
plugin adds, moves or removes a lamp: `python tools/farshade/lamps.py --out <Data folder>` (one to three minutes; `--count` only counts). Tests:
`python tools/farshade/lamps-test.py --lamps <...>/Tamriel.lamps --map <...>/Tamriel.128.far`; every town at night, without and with:
`python tools/farshade/lamps-view.py --data <Data folder> --map <...>/Tamriel.128.far --out <picture.jpg>`.

The far shade (2026-12-23) is three shaders of our own, copied by the same script to `Shaders\FarShade`, and one map for each
outside world, `Data\textures\dovakarn\farshade\<World>.<128|64>.far`. The maps are baked from the distant views players get, so bake
them again whenever those are generated again: `python tools/farshade/bake.py --objects <DynDOLOD's meshes\terrain> --land <xLODGen's
meshes\terrain> --out <Data folder>` (Python 3 with numpy and moderngl, texconv; about 2 minutes for Tamriel on an RTX 4090).
`python tools/farshade/compile.py` compiles its shaders in every set of switches; `far.py picture` draws a view with it and
`near.py` looks for places near a player that would be wrongly dark.

Screen Space GI's folder holds one file of our own, `giDovakarn.cs.hlsl` (2026-12-23): the same script copies it with the rest. Without it the
official light pass runs and the log says so. `python tools/card/ssgi-test.py` holds the two against each other on this PC's graphics card: run it
after every change of either, and after every update of Community Shaders that touches `gi.cs.hlsl`.
`DownsampleShadowDovakarn.hlsl` (the soft shadow map) is the one file of ours in the official Volumetric Shadows folder; the script copies it alone.
Test: `python tools/card/shade.py`.

Joined grass (2026-12-23) is this fork's `RunGrass.hlsl` once more, as `RunGrassJoin.hlsl`, and `package/Shaders/GrassJoin`; the same script
copies both. If one is missing it stays off and the log says so.
`python tools/grassjoin/join-test.py --cache <a grass cache's Data/Grass>` holds a joined draw against the game's way of drawing, to the last
bit, on the graphics card and on Windows' software renderer: run it after every change of the grass vertex shader or the wind.
`python tools/grassjoin/field.py --out <folder>` draws the real grass at the reference spot and says what it costs the card: for choosing the
Thin switches.

Relief in the ground (2026-12-23) is this fork's `Lighting.hlsl` once more, as `LightingGround.hlsl`, and `package/Shaders/Ground`; the same script
copies both. If one is missing it stays off and the log says so. After every change of `Ground.hlsli` or a `GROUND` block raise
`DovakarnGroundDepth::kShaderRevision` once it has been with players. `python tools/ground/compile.py --base <branch>` compiles every land shader and
proves the others unchanged; `python tools/ground/ground-test.py` holds the relief against a reference on the graphics card;
`python tools/ground/ground-picture.py --out <folder>` draws tundra, forest, road, snow and the Reach with and without it.
