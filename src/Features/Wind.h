#pragma once

// Dovakarn fork of Community Shaders (GPL-3.0 with the Modding and Linking exceptions): wind on grass and leaves.
// Written by the Dovakarn team, 2026-12-23, after the Wind feature of Open Shaders by alandtse and contributors
// (https://github.com/alandtse/open-shaders, commit db6d688b, GPL-3.0-or-later with the same two exceptions).
//
// It needs its files in Data\Shaders (Features\Wind.ini, Wind\Wind.hlsli, and RunGrassWind.hlsl, LightingWind.hlsl and
// UtilityWind.hlsl, which are this fork's package\Shaders\RunGrass.hlsl, Lighting.hlsl and Utility.hlsl under a name of
// their own) and Enabled in both of these files, section [Wind]:
//   Data\SKSE\Plugins\CommunityShaders_Dovakarn.ini        the player's own (the launcher's row "Wind in grass and trees")
//   Enabled=1      ; 0 (default): nothing of it runs, no shader is compiled with it, no buffer is made or bound
//   Data\SKSE\Plugins\CommunityShaders_DovakarnServer.ini  the server's, the same for everyone
//   Enabled=1      ; (default) 0: off for every player, whatever their own file says
// What it costs and how it looks, in the server's file (the same key in the player's own wins, for a trial):
//   Strength=1     ; how far everything leans, 0 to 2
//   Reach=6144     ; units from the camera where it starts to fade (500 to 20000); two thirds further on grass and trees only
//                  ; move as the game moves them. The cheapest thing to cut: what is past it costs next to nothing
//   FineGusts=1    ; 0: without the small ripples in the big gusts, which are half the work of the weather's wind
//   Trees=1        ; 0: grass only
//   KeptShadowsUpTo=0 ; only with [Perf] FarCascadeCacheTrees=1: the weather's wind up to which the kept far shadow map (DovakarnShadows.h) leaves
//                  ; trees in it; above it, and with a gust in the air, they are drawn into it every time. 1 or more: never drawn for the wind.
//                  ; 0 since 24/12/2026: with 0.35 the woods' kept map differed from a fresh one in 2 of 100 covered dots
//   Cloth=1        ; how hard the weather's gusts, shouts, explosions and dragons push cloaks (src/Dovakarn/ClothWind.h), 0 to 3; 0:
//                  ; not at all. Faster HDT-SMP blows an even wind on cloth besides, by its configs.json
// For tests, in the player's own file only:
//   Log=1          ; debug: every 600 frames, what it costs the main thread, the wind, the gusts in the air
//   TestWind=-1    ; debug: this wind (0 to 100) in place of the weather's
//   TestAngle=-1   ; debug: this direction (degrees from east, anticlockwise) in place of the weather's
//   TestGust=0     ; debug: once each time the file changes: 1 a shout from the camera, 2 an explosion 1500 units ahead,
//                  ; 3 a dragon flying low over the camera, 4 its landing 1500 units ahead
// Both files are read again when one changes (DovakarnShadows::Poll); Enabled then drops the compiled grass, lighting and
// depth shaders, so off is really off.

#include "Dovakarn/ClothWind.h"
#include "Feature.h"

#include <mutex>
#include <span>

class ConstantBuffer;

struct Wind : Feature
{
	// Raise when Wind.hlsli or the code that calls it changes: it is in the name of the cached vertex shaders
	static constexpr int kShaderRevision = 5;

	virtual inline std::string GetName() override { return "Wind"; }
	virtual inline std::string GetShortName() override { return "Wind"; }
	virtual inline std::string_view GetShaderDefineName() override { return "WIND"; }
	virtual inline bool HasShaderDefine(RE::BSShader::Type t) override
	{
		return t == RE::BSShader::Type::Grass || t == RE::BSShader::Type::Lighting || t == RE::BSShader::Type::Utility;
	}
	virtual std::string_view GetCategory() const override { return FeatureCategories::kGrass; }
	virtual bool IsInMenu() const override { return false; }
	virtual bool DrawFailLoadMessage() const override { return false; }

	/** @brief Reads the switch; without it the feature takes itself out before the first shader is compiled. */
	virtual void PostPostLoad() override;

	/** @brief Between two frames: moves the wind on and hands the shader what it needs. */
	virtual void Reset() override;
	virtual void EarlyPrepass() override { Bind(); }
	virtual void Prepass() override { Bind(); }

	// Turning this on or off never throws a player's whole shader cache away: its shaders have files of their own
	virtual bool ValidateCache(CSimpleIniA&) override { return true; }
	virtual void WriteDiskCacheInfo(CSimpleIniA&) override {}

	/** @brief Once a frame, on or off: takes up a switches file that changed while the game runs. */
	void PollSwitches();

	/** @brief True for the vertex shaders that hold wind code, which get cache files of their own. */
	bool ChangesShader(RE::BSShader::Type a_type, bool a_vertex, uint32_t a_descriptor) const;

private:
	struct Switches
	{
		bool enabled = false;
		bool log = false;
		float strength = 1;
		float reach = 6144;
		bool fineGusts = true;
		bool trees = true;
		float keptShadowsUpTo = 0.0f;
		float cloth = 1;
		int testWind = -1;
		int testAngle = -1;
		int testGust = 0;
	};

	static Switches Read();
	void Take(const Switches& a_switches);
	void InstallHooks();
	void Bind() const;
	void UpdateDragons(float a_seconds, const RE::NiPoint3& a_camera);
	void StartTest(int a_test, const RE::NiPoint3& a_camera);
	/** @brief Who near the camera may wear cloth, the player first; how far each stands in the lee of something is felt for with one ray a frame. */
	std::span<const DovakarnWind::Wearer> FindWearers(float a_seconds, const RE::NiPoint3& a_camera, const DovakarnWind::GpuWind& a_wind);

	bool available = false;  // its files are installed
	uint32_t seenRereads = 0;
	Switches switches;
	int pendingTest = 0;

	std::unique_ptr<ConstantBuffer> buffer;

	std::mutex lock;  // the hooks add gusts from the game's own threads
	std::vector<std::pair<DovakarnWind::Gust, bool>> arrived;  // true: an explosion
	DovakarnWind::Field field;

	struct Dragon
	{
		RE::ActorHandle handle;
		RE::FormID id = 0;
		RE::NiPoint3 position;
		RE::NiPoint3 velocity;
		float sinceBeat = 0;
	};
	struct DragonMove
	{
		RE::FormID id;
		int kind;  // 0 wing beat, 1 landing, 2 heavy landing
	};
	std::vector<Dragon> dragons;
	std::vector<DragonMove> dragonMoves;
	float sinceSearch = 0;
	float testDragon = -1;  // seconds into the pretend flight
	RE::NiPoint3 testStart, testVelocity;

	struct Shelter
	{
		RE::FormID id;
		float open, towards;  // now, and where it is going
		uint32_t seen;        // the frame somebody was last here
		float since;          // seconds since the wind was last felt for at them
	};
	std::vector<Shelter> shelters;
	std::vector<DovakarnWind::Wearer> wearers;
	uint32_t wearerFrame = 0;

	struct Cost
	{
		uint32_t frames = 0;
		int64_t ticks = 0, worst = 0;
		std::size_t gusts = 0;
		// what blew: shouts and breaths, explosions, wing beats told by the dragon's animation, those of one hovering
		// without a word, landings
		uint32_t cones = 0, blasts = 0, beats = 0, quietBeats = 0, landings = 0;
		int rayLayer = -1;  // what the player's own ray against the wind last met, -1 nothing, and how far off
		float rayAway = 0;
	} cost;
	float sinceSwitch = -1;  // seconds since Enabled was turned on, until the shaders it dropped are back
	uint32_t quietFrames = 0;
	float stillFor = 60;  // seconds since the trees last moved further than the game sways them itself

	struct DragonEvents : RE::BSTEventSink<RE::BSAnimationGraphEvent>
	{
		RE::BSEventNotifyControl ProcessEvent(const RE::BSAnimationGraphEvent* a_event, RE::BSTEventSource<RE::BSAnimationGraphEvent>*) override;
	} dragonEvents;

	struct ConeProjectile_UpdateImpl
	{
		static std::uintptr_t thunk(RE::ConeProjectile* a_this, float a_delta);
		static inline REL::Relocation<decltype(thunk)> func;
	};
	struct Explosion_Update
	{
		static std::uintptr_t thunk(RE::Explosion* a_this, float a_delta);
		static inline REL::Relocation<decltype(thunk)> func;
	};
};
