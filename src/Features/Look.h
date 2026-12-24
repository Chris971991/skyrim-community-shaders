#pragma once

// Dovakarn fork of Community Shaders (GPL-3.0 with the Modding and Linking exceptions): how the whole picture and the distance
// look. Written by the Dovakarn team, 2026-12-23; the maths is our own (src/Dovakarn/LookAir.h), from textbook formulas.
//
// What it does, each with a number of its own (0: as it was, 1: as built):
//   Curve       by day a soft top instead of a wall of white, and fuller colours; what is dark, nights, indoors, menus: untouched
//   Night       by moonlight what is dim turns from grey and straw to blue, as bright as it was, and brown wood to grey, never to violet; lamps,
//               windows however far, fires and stars keep theirs
//   Moon        how strong the moon's light is, 1 as the game has it: only what it falls on
//   NightSky    how strong the night sky's own light is, 1 as the game has it: what the moon does not reach is dim, not black (0.5 to 4)
//   Shade       shade at noon near by is dim, never black: what sees no sky gets more of the sky's light than Skylighting left it (DeepShade), and what
//               the game's curve pushes to nothing gets up to twice its light back; nothing brighter than a fifth of white, nothing far, nothing with a low sun
//   DeepShade   the least of the sky's light in a place that sees none of it, from dawn to dusk and half as much at night: 0.15 with 0, 0.35 with 1, 0.55 with 2
//               (the back of an open stable, a gateway, the floor of a dense wood). Skylighting's own number, so nothing without it, and nothing indoors
//   FogLight    under a white fog the sky's light is as strong as the fog is bright (up to three times), as it comes from everywhere, and has the fog's
//               colour, not a blue sky's; storms and dark fogs stay
//   Land        a third less of a bright day's sun on everything under the sky, so that the sky is the brightest thing. Shade keeps the sky's
//               light and lamps, torches and fires keep all of theirs
//   Air         past 12,000 units (where the server stops showing players to each other) our own haze: real distance, blue first,
//               thick in the valleys and thin round the peaks, ending in the colour of the sky's own horizon. Nearer it is the
//               game's own fog, to the bit. Never thinner than the weather's own
//   AirReach    over the Reach it lies in the valleys, so from the heights the mountains behind stay dark
//   SunGlow     the light of a low sun in that haze
//   FarLeaves   the sun's light that comes through a leaf, for trees too far away to have it from the game
//   FarSharpen  what is far gets less sharpening than what is near, in native anti-aliasing, FSR and DLSS alike
//   FarSnow     a softer edge of the snow on far rock
//   Grass       shade at the foot of the grass, no paper-white tips
//   Sky         the sky's own dither one step high again, not ten: that was a checkerboard on a still picture
//   Mist        the mist round far mountains keeps its own light: it had the haze of a level look and went blue
//   Field       a field of grass is not of one colour and height all over (Shaders/GrassField); FieldKind which way, FieldTall how much of the
//               height, FieldSpare one more number for a trial
//   Eye         by day a view that is dark all over (a wood, a ravine) is seen brighter, as an eye that has been there for a minute sees it: the
//               most light it gains; EyeFrom and EyeFull how light the view is where that starts and where it has all of it; EyeShow=1 shows the number
//   Flame       fire and what it lights stay orange when they are bright; the game's curve made cream and white of them. While the sun is down,
//               and indoors, all that has a flame's colour within 14,000 units; by day only the fires themselves; nothing while a low sun is orange too
//   DayFire     lamps and fires out of doors give way to daylight: a glow close round the flames in the sun, all of their light in a dark arch, at night
//               and indoors. Four numbers with it (Dovakarn/DayFire.h): DayFireGlow, DayFireReach, DayFireShade and DayFireRound
//   FarWater    water past 8,192 units is what it is near by: a mirror along its surface, dark from above. The game's shader makes a full mirror of all
//               of it (a flag in the frame's numbers, FrameParams.w, that Skyrim leaves at 0), so from a hill every lake and river was a flat pale patch.
//               Not on the world map, whose water keeps the mirror's blue
//   Clouds      our own cloud pictures (textures\dovakarn\sky) lit from where the sun is; any other cloud keeps its own sum
//
// It needs its files in Data\Shaders (Features\Look.ini, Look\Look.hlsli, Look\Clouds.hlsli, Look\SharpenCS.hlsl, and ISHDRLook, ISSAOCompositeLook, ISTemporalAALook,
// SkyLook, LightingLook, RunGrassLook and EffectLook.hlsl, which are this fork's package\Shaders files under a name of their own, so that a
// player's compiled shaders stay valid but for the three dozen that change) and, section [Look]:
//   Data\SKSE\Plugins\CommunityShaders_DovakarnServer.ini  the server's, the same for everyone
//   Enabled=0      ; 1: on. Off is the picture as it was, to the bit
//   Curve=1 Night=1 Moon=1.5 NightSky=1.7 Shade=1 DeepShade=1 FogLight=1 Land=1 Air=1 AirThick=1 AirHeight=1 AirReach=1 SunGlow=1 FarLeaves=1 FarSharpen=1 FarSnow=1 Grass=1 Sky=1 Clouds=1 Mist=1 FarWater=1 Grade=0
//   Field=1 FieldKind=1 FieldTall=1 FieldSpare=0 Flame=1 DayFire=1 DayFireGlow=0.35 DayFireReach=130 DayFireShade=0.2 DayFireRound=1
// The same keys in Data\SKSE\Plugins\CommunityShaders_Dovakarn.ini (the player's own) win, for a trial; there also
//   Log=1          ; debug: every 600 frames, the moment, the numbers and what they cost the main thread
// Both are read again when one changes (DovakarnShadows::Poll); Enabled then drops the compiled shaders of the types it changes.

#include "Dovakarn/LookAir.h"
#include "Feature.h"

class ConstantBuffer;

struct Look : Feature
{
	// Raise when Look.hlsli or the code that calls it changes: it is in the name of the cached pixel shaders
	static constexpr int kShaderRevision = 13;

	virtual inline std::string GetName() override { return "Look"; }
	virtual inline std::string GetShortName() override { return "Look"; }
	virtual std::string_view GetCategory() const override { return FeatureCategories::kSky; }
	virtual bool IsInMenu() const override { return false; }
	virtual bool DrawFailLoadMessage() const override { return false; }

	/** @brief Reads the switch; without it the feature takes itself out before the first shader is compiled. */
	virtual void PostPostLoad() override;

	/** @brief Between two frames: hands the shaders their numbers. */
	virtual void Reset() override;
	virtual void EarlyPrepass() override { Bind(); }
	virtual void Prepass() override { Bind(); }

	// Turning this on or off never throws a player's whole shader cache away: its shaders have files of their own
	virtual bool ValidateCache(CSimpleIniA&) override { return true; }
	virtual void WriteDiskCacheInfo(CSimpleIniA&) override {}

	/** @brief Once a frame, on or off: takes up a switches file that changed while the game runs. */
	void PollSwitches();

	/** @brief After the sky worked out its colours and fog: reads them, and leaves fog there that follows our air (for water and effects). */
	void OnSkyUpdateColors(RE::Sky* a_sky);

	/** @brief The hour, weather, sun and fog as the sky was last worked out, for our other parts. */
	const DovakarnLook::Moment& Now() const { return moment; }
	const DovakarnLook::Tuning& Numbers() const { return switches.tuning; }

	/** @brief What becomes of the sky's light on the land, for the cube of colours the engine is about to use; nothing for any cube but the sky's own. */
	const DovakarnLook::LandLight* SkyLight(const void* a_cube) const;

	/** @brief What the frame's numbers say of far water: 1 as near water, 0 a mirror of the sky as the game has it. */
	float FarWater() const { return loaded && switches.enabled ? switches.tuning.farWater : 0; }

	/** @brief The least of the sky's light a place gets, for the shaders of Skylighting; what they were set to indoors, and with the look off. */
	float LeastSkyLight(float a_asSet) const { return loaded ? DovakarnLook::LeastSkyLight(a_asSet, DovakarnLook::SkyShade(moment, switches.tuning), switches.tuning.deepShade) : a_asSet; }

	/** @brief True for the shaders that hold code of the look, which get cache files of their own: pixel shaders, and both halves of the grass. */
	bool ChangesShader(const RE::BSShader& a_shader, uint32_t a_descriptor) const;

	/** @brief Compiles the one pass of its own, which takes the place of the upscaler's sharpening. */
	virtual void SetupResources() override { CompileSharpen(); }
	virtual void ClearShaderCache() override;

	/** @brief True while what is far gets less of an upscaler's sharpening: FSR and DLSS then leave that last step to Sharpen(). */
	bool EasesSharpening() const;

	/**
	 * @brief The upscaler's sharpening (AMD's RCAS), as strong as it was on what is near, a third of that from 12,000 units on.
	 * @param a_picture The upscaled picture.
	 * @param a_out Where the sharpened one goes.
	 * @param a_strength Of the sharpening near by, as RCAS counts it (0 to 1).
	 * @param a_exposure What the picture is multiplied by for the sharpening's own limits.
	 */
	void Sharpen(ID3D11ShaderResourceView* a_picture, ID3D11UnorderedAccessView* a_out, float a_strength, float a_exposure);

	/** @brief The numbers to the shaders; again before the picture is finished, as others use the slots too. */
	void Bind();

	/** @brief Round the pass that finishes the picture: the numbers, and how far everything is, which tells a lamp's light from an evening sky. */
	void BeginPicture();
	void EndPicture();

private:
	struct Switches
	{
		bool enabled = false;
		bool log = false;
		DovakarnLook::Tuning tuning;
	};

	static Switches Read();
	void Take(const Switches& a_switches);
	/** @brief Out of doors where this is meant to be seen: Skyrim, Solstheim and the Forgotten Vale under their own sky. */
	bool Outside(const RE::Sky* a_sky);
	void PutBack(RE::Sky* a_sky);
	/** @brief What fire's colour depends on, for `moment`: indoors and in any world, with no map, load screen or main menu open. */
	void SeeFlames(const RE::Sky* a_sky);
	void CompileSharpen();

	struct SharpenNumbers
	{
		float strength = 0, exposure = 1, unused[2]{};
	};

	bool available = false;  // its files are installed
	uint32_t seenRereads = 0;
	Switches switches;

	bool outside = false;
	DovakarnLook::Moment moment;
	DovakarnLook::LandLight land;
	DovakarnLook::GpuLook now;    // as the sky was last worked out
	DovakarnLook::GpuLook shown;  // in the buffer
	std::unique_ptr<ConstantBuffer> buffer;
	bool pictureHasDepth = false;
	winrt::com_ptr<ID3D11ComputeShader> sharpen;
	std::unique_ptr<ConstantBuffer> sharpenNumbers;

	// The fog we left in the sky, and the game's own that stood there
	bool written = false;
	DovakarnLook::Fog ours, game;

	struct Cost
	{
		uint32_t frames = 0, updates = 0;
		int64_t ticks = 0;
	} cost;
};
