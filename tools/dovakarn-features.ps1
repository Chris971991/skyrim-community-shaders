# Copies the Community Shaders features Dovakarn serves to its players out of this fork, at the fork's own commit, into
# <Out>\Shaders (the layout of a game's Data folder): each feature's Shaders\Features\<Name>.ini and its shader folder.
# The DLL is built from the same commit (DOVAKARN-BUILD.md), so the shaders always match the plugin that compiles them.
#   powershell -File tools\dovakarn-features.ps1 -Out <folder>
# Dovakarn copies them into its server's player-settings folder (skyrp server-admin/player-settings/Shaders).
param([Parameter(Mandatory)][string]$Out)
$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent (Split-Path -Parent $MyInvocation.MyCommand.Path)
# The features served (folder under features\). Not served: Terrain Helper (needs its own plugin, TerrainHelper.esp),
# Exponential Height Fog (unreleased in 1.8.3, off by default with no tuned look).
# Wind (2026-12-23): Dovakarn's own, after Open Shaders' Wind (its files say so). It also needs this fork's three shaders with
# the wind in them, copied under names of their own (last lines here; why: DOVAKARN-BUILD.md).
# Look (2026-12-23): Dovakarn's own (day grade, air past 12,000 units, far trees and snow, grass by day, the sky's dither). Seven
# of this fork's shaders carry it under names of their own too; which file goes under which names: $ours, below.
# FarShade (2026-12-23): Dovakarn's own (shade and sky light of the far world). Its shaders lie in package\Shaders\FarShade; its
# maps (textures\dovakarn\farshade\<World>.<128|64>.far) are baked from the distant views the server serves: tools\farshade\bake.py.
# The far lamps' two (2026-12-24, FarLamps.h) lie there too; their files (<World>.lamps, beside the maps) come out of the load order:
# tools\farshade\lamps.py.
# Joined grass (2026-12-23): Dovakarn's own (GrassJoin.h). RunGrass.hlsl under one more name, and package\Shaders\GrassJoin.
# The ground's relief (2026-12-23): Dovakarn's own (GroundDepth.h). Lighting.hlsl under one more name, and package\Shaders\Ground. The height
# pictures come with the mod they belong to, not from here.
# Screen-Space Shadows is a core feature (the Nexus download has it too); it is served because Dovakarn changed it (its
# distance fade, DOVAKARN_CHANGES.txt), and its shaders must match this DLL's constant buffer.
# Hair Specular (2026-12-19): the one released add-on that changes the picture and was not served; the Nexus 1.8.3
# Lighting.hlsl already carries its CS_HAIR code, so only its INI, Hair.hlsli and TangentShift.dds are needed.
# Upscaling: its FSR 3.1 upscaler is built into the plugin (MIT, AMD FidelityFX SDK). NVIDIA's DLSS is served too since
# 2026-12-23: the four files it needs and their two licences, unchanged, from its Streamline folder. Not from there: NVIDIA
# Reflex and PCL (sl.reflex.dll, sl.pcl.dll, a licence of its own); without them the plugin asks for DLSS alone. Never its
# FidelityFX folder (FSR frame generation through a D3D12 swap chain: not offered, measured to halve the real frame rate on
# a main-thread bound PC).
$features = @('Wetness Effects', 'Skylighting', 'Terrain Blending', 'Terrain Variation', 'Screen Space GI', 'Screen-Space Shadows', 'Hair Specular', 'Upscaling', 'Wind', 'Look')
$skip = @('Upscaling\FidelityFX\', 'Upscaling\Streamline\sl.reflex.dll', 'Upscaling\Streamline\sl.pcl.dll', 'Upscaling\Streamline\reflex.license.txt')
foreach ($f in $features) {
  $src = Join-Path $root "features\$f\Shaders"
  if (-not (Test-Path $src)) { throw "$f has no Shaders folder at $src" }
  foreach ($file in Get-ChildItem $src -Recurse -File) {
    $rel = $file.FullName.Substring($src.Length + 1)
    if ($skip | Where-Object { $rel.StartsWith($_) }) { continue }
    $dest = Join-Path $Out "Shaders\$rel"
    New-Item -ItemType Directory -Force (Split-Path -Parent $dest) | Out-Null
    Copy-Item $file.FullName $dest -Force
    "Shaders\$rel"
  }
}
# The fork's own versions of official shaders, under names of our own beside them (never over the official file)
$ours = @{
  Wind = @('RunGrass', 'Lighting', 'Utility')
  Look = @('ISHDR', 'ISSAOComposite', 'ISTemporalAA', 'Sky', 'RunGrass', 'Lighting', 'Effect')
  Join = @('RunGrass')
  Ground = @('Lighting')
}
foreach ($feature in 'Wind', 'Look', 'Join', 'Ground') {
  foreach ($name in $ours[$feature]) {
    Copy-Item (Join-Path $root "package\Shaders\$name.hlsl") (Join-Path $Out "Shaders\$name$feature.hlsl") -Force
    "Shaders\$name$feature.hlsl"
  }
}
# One shader of ours beside those of an official feature that every player already has (2026-12-23, CardCuts.h)
New-Item -ItemType Directory -Force (Join-Path $Out 'Shaders\VolumetricShadows') | Out-Null
Copy-Item (Join-Path $root 'features\Volumetric Shadows\Shaders\VolumetricShadows\DownsampleShadowDovakarn.hlsl') (Join-Path $Out 'Shaders\VolumetricShadows\DownsampleShadowDovakarn.hlsl') -Force
'Shaders\VolumetricShadows\DownsampleShadowDovakarn.hlsl'
foreach ($folder in 'FarShade', 'GrassJoin') {
  New-Item -ItemType Directory -Force (Join-Path $Out "Shaders\$folder") | Out-Null
  foreach ($file in Get-ChildItem (Join-Path $root "package\Shaders\$folder") -File) {
    Copy-Item $file.FullName (Join-Path $Out "Shaders\$folder\$($file.Name)") -Force
    "Shaders\$folder\$($file.Name)"
  }
}
New-Item -ItemType Directory -Force (Join-Path $Out 'Shaders\Ground') | Out-Null
Copy-Item (Join-Path $root 'package\Shaders\Ground\Ground.hlsli') (Join-Path $Out 'Shaders\Ground\Ground.hlsli') -Force
'Shaders\Ground\Ground.hlsli'
