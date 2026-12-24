// Dovakarn fork of Community Shaders (GPL-3.0 with the Modding and Linking exceptions): see DayFire.h for what this is and its switches.
#include "Dovakarn/DayFire.h"

#include "Features/InverseSquareLighting.h"
#include "Features/InverseSquareLighting/Common.h"
#include "Features/Look.h"
#include "Globals.h"
#include "State.h"
#include "Utils/Game.h"

#include "RE/B/bhkPickData.h"

namespace
{
	constexpr float kMoved = 48;       // a lamp that moved this far is looked at again (a torch in a hand)
	constexpr float kElsewhere = 512;  // this far, and it is another lamp at the same address
	constexpr float kAgain = 8;        // seconds after which one that stands still may be looked at again: walls come in after lamps, gates open
	constexpr float kHurry = 40;       // one that moved is due this many times sooner
	constexpr float kFollows = 0.4f;   // seconds a change of the sky takes
	constexpr uint32_t kForget = 3600;  // frames
	constexpr int kFirstRays = 8, kRays = 1;  // a frame, for a lamp nobody has looked at yet, and for any other

	struct Lamp
	{
		RE::NiPoint3 at;
		RE::FormID record = 0, owner = 0;
		uint32_t seen = 0;
		float sky = 1, towards = 1;  // the share of open sky; until it has been looked at the lamp stands in the open
		float own = 1;               // what it sees of it itself, for the log
		float since = 0;             // seconds since the last look
		bool looked = false, moved = false, spell = false;
		float strength = 0, reach = 0;  // as the game has it, for the log
		DovakarnLook::LampLeft left;
	};

	ankerl::unordered_dense::map<const void*, Lamp> lamps;
	uint32_t frame = 0;
	bool elsewhere = false;  // a load screen or the main menu is open, or was a frame ago

	/** @brief The lamp that is being looked at, a ray or a few a frame. */
	struct Asking
	{
		const void* id = nullptr;
		RE::NiPoint3 from;
		DovakarnLook::SkyLook look;
	} asking;

	struct Told
	{
		uint32_t frames = 0, looks = 0, rays = 0;
		int64_t ticks = 0, worst = 0, now = 0;
	} told;
	bool telling = false;

	struct Watch
	{
		LARGE_INTEGER start{};
		Watch()
		{
			if (telling)
				QueryPerformanceCounter(&start);
		}
		~Watch()
		{
			if (!telling || !start.QuadPart)
				return;
			LARGE_INTEGER end;
			QueryPerformanceCounter(&end);
			told.now += end.QuadPart - start.QuadPart;
		}
	};

	bool Day()
	{
		const auto& look = globals::features::look;
		return look.loaded && look.Now().daylight > 0 && look.Numbers().dayFire > 0 && !globals::state->IsMainOrLoadingMenuOpen();
	}

	/** @brief One ray for the lamp being looked at. What moves (people, clutter) says nothing either way; what is no wall hides no sky. */
	void Ask(RE::TES& a_tes)
	{
		const auto ray = asking.look.Next();
		const RE::NiPoint3 along{ ray.along[0], ray.along[1], ray.along[2] }, start = asking.from + RE::NiPoint3{ ray.from[0], ray.from[1], ray.from[2] };
		const RE::NiPoint3 from = start + along * ray.start, to = start + along * ray.end;
		const float scale = RE::bhkWorld::GetWorldScale();
		RE::bhkPickData pick{};
		pick.rayInput.from = RE::hkVector4(from.x * scale, from.y * scale, from.z * scale, 0.0f);
		pick.rayInput.to = RE::hkVector4(to.x * scale, to.y * scale, to.z * scale, 0.0f);
		pick.rayInput.filterInfo.filter = static_cast<std::uint32_t>(RE::COL_LAYER::kPathPick);
		a_tes.Pick(pick);
		++told.rays;
		const auto* hit = pick.rayOutput.rootCollidable;
		switch (hit ? hit->GetCollisionLayer() : RE::COL_LAYER::kUnidentified) {
		case RE::COL_LAYER::kStatic:
		case RE::COL_LAYER::kAnimStatic:
		case RE::COL_LAYER::kTransparent:
		case RE::COL_LAYER::kTerrain:
		case RE::COL_LAYER::kGround:
			asking.look.Hear(true, false);
			break;
		case RE::COL_LAYER::kClutter:
		case RE::COL_LAYER::kWeapon:
		case RE::COL_LAYER::kProjectile:
		case RE::COL_LAYER::kBiped:
		case RE::COL_LAYER::kBipedNoCC:
		case RE::COL_LAYER::kCharController:
		case RE::COL_LAYER::kDeadBip:
			asking.look.Hear(false, false);
			break;
		default:
			asking.look.Hear(true, true);
		}
	}

	Lamp& Find(const void* a_id, const RE::NiPoint3& a_at, RE::FormID a_record)
	{
		auto& lamp = lamps[a_id];
		if (!lamp.seen || lamp.record != a_record || lamp.at.GetSquaredDistance(a_at) > kElsewhere * kElsewhere) {
			lamp = {};
			lamp.at = a_at;
			lamp.record = a_record;
			if (asking.id == a_id)
				asking = {};
		}
		return lamp;
	}

	void Take(LightLimitFix::LightData& a_light, Lamp& a_lamp, const RE::NiPoint3& a_at)
	{
		using Flags = LightLimitFix::LightFlags;
		a_lamp.seen = frame;
		if (a_lamp.at.GetSquaredDistance(a_at) > kMoved * kMoved)
			a_lamp.at = a_at, a_lamp.moved = true;
		const bool inverse = a_light.lightFlags.any(Flags::InverseSquare);
		a_lamp.strength = std::max({ a_light.color.x, a_light.color.y, a_light.color.z }) * a_light.fade * (inverse ? 0.25f : 1.0f);  // (Inverse Square Lighting counts in fours)
		a_lamp.reach = a_light.radius;
		a_lamp.left = {};
		if (a_lamp.spell || a_light.radius <= 1 || a_light.lightFlags.any(Flags::Disabled))
			return;

		const auto& look = globals::features::look;
		a_lamp.left = DovakarnLook::LampByDay(a_lamp.strength, a_lamp.reach, a_lamp.sky, look.Now().daylight, look.Numbers());
		if (a_lamp.left.strength >= 1)
			return;
		a_light.fade *= a_lamp.left.strength;
		a_light.radius *= a_lamp.left.reach;
		if (a_light.invRadius > 0)
			a_light.invRadius = 1 / a_light.radius;
		if (inverse)
			a_light.fadeZone = std::max(a_light.fadeZone, 1 / a_light.radius);  // (one over its radius, or over 252 units where it reaches further)
	}

	void Tell()
	{
		LARGE_INTEGER frequency;
		QueryPerformanceFrequency(&frequency);
		const auto micro = [&](int64_t a_ticks) { return static_cast<double>(a_ticks) * 1e6 / static_cast<double>(frequency.QuadPart); };
		uint32_t here = 0, down = 0, dark = 0, spells = 0, waiting = 0;
		std::vector<const Lamp*> strongest;
		for (const auto& [id, lamp] : lamps) {
			if (frame - lamp.seen > 2)
				continue;
			++here;
			waiting += !lamp.looked;
			if (lamp.spell)
				++spells;
			else if (lamp.left.strength < 0.98f)
				++down;
			else
				++dark;
			if (!lamp.spell)
				strongest.push_back(&lamp);
		}
		const auto& look = globals::features::look;
		std::string names;
		const std::size_t count = std::min<std::size_t>(strongest.size(), 6);
		std::partial_sort(strongest.begin(), strongest.begin() + count, strongest.end(), [](const Lamp* a, const Lamp* b) { return a->strength > b->strength; });
		for (std::size_t i = 0; i < count; ++i) {
			const auto& l = *strongest[i];
			names += fmt::format("; {:08X} sees {:.0f}% of the sky, {:.0f}% with what is round it: {:.2f} to {:.2f}, reach {:.0f} to {:.0f}", l.owner, l.own * 100, l.sky * 100, l.strength, l.strength * l.left.strength, l.reach, l.reach * l.left.reach);
		}
		logger::info("[Dovakarn look] fires by day: daylight {:.2f}, {} lights here, {} turned down, {} in the dark keep theirs, {} are spells; {} still to look at, {} looks and {} rays in {} frames, "
					 "{:.1f} microseconds a frame, worst {:.1f}{}",
			look.Now().daylight, here, down, dark, spells, waiting, told.looks, told.rays, told.frames, micro(told.ticks) / told.frames, micro(told.worst), names);
	}
}

namespace DovakarnDayFire
{
	void Tick(bool a_log)
	{
		told.ticks += told.now, told.worst = std::max(told.worst, told.now), told.now = 0;
		if (telling && ++told.frames >= 600) {
			if (Day())
				Tell();
			told = {};
		}
		telling = a_log;
		++frame;
		if (globals::state->IsMainOrLoadingMenuOpen()) {  // (and this can be another thread: leave the lamps alone)
			elsewhere = true;
			return;
		}
		if (std::exchange(elsewhere, false))  // the next place has lamps of its own
			lamps.clear(), asking = {};
		if (!Day())
			return;

		Watch watch;
		if (frame % 600 == 0)
			std::erase_if(lamps, [](const auto& a_pair) { return frame - a_pair.second.seen > kForget; });

		// Whose turn it is: the nearest nobody has looked at yet, else the one that waited longest
		const float seconds = globals::game::deltaTime ? std::clamp(*globals::game::deltaTime, 0.0f, 0.5f) : 0.0f;
		const float step = 1 - std::exp(-seconds / kFollows);
		const auto camera = globals::features::lightLimitFix.eyePositionCached;
		const void* next = nullptr;
		float longest = 0;
		for (auto& [id, lamp] : lamps) {
			lamp.sky += (lamp.towards - lamp.sky) * step;
			lamp.since += seconds;
			if (lamp.spell || frame - lamp.seen > 2)
				continue;
			const float waited = lamp.looked ? lamp.since * (lamp.moved ? kHurry : 1) : 1e12f - lamp.at.GetSquaredDistance(camera);
			if (waited > std::max(longest, kAgain))
				next = id, longest = waited;
		}
		auto* tes = RE::TES::GetSingleton();
		if (!tes)
			return;
		if (!asking.id && next) {
			auto& lamp = lamps.at(next);
			asking = { next, lamp.at };
			lamp.moved = false;
		}
		const auto found = lamps.find(asking.id);
		if (found == lamps.end()) {
			asking = {};
			return;
		}
		auto& lamp = found->second;
		for (int i = lamp.looked ? kRays : kFirstRays; i > 0 && !asking.look.Done(); --i)
			Ask(*tes);
		if (!asking.look.Done())
			return;
		lamp.towards = asking.look.Sky(globals::features::look.Numbers().dayFireRound, lamp.towards);
		lamp.own = asking.look.Sky(0, lamp.own);
		if (!lamp.looked)
			lamp.sky = lamp.towards;
		lamp.looked = true;
		lamp.since = 0;
		asking = {};
		++told.looks;
	}

	bool IsSpell(const RE::NiAVObject* a_light, RE::FormID a_record)
	{
		auto* owner = a_light ? a_light->GetUserData() : nullptr;
		if (!owner || owner->Is(RE::FormType::Reference))
			return false;
		auto* actor = owner->As<RE::Actor>();
		if (!actor)
			return true;  // an arrow, a bolt of fire, a wall of flames, a blast
		if (!a_record) {
			const auto* held = actor->GetEquippedObject(true);
			return !held || !held->Is(RE::FormType::Light);
		}
		const auto* light = RE::TESForm::LookupByID<RE::TESObjectLIGH>(a_record);
		return !light || !light->CanBeCarried();
	}

	void TurnDown(LightLimitFix::LightData& a_light, RE::NiLight* a_lamp)
	{
		if (!Day() || !a_lamp)
			return;
		Watch watch;
		const RE::FormID record = globals::features::inverseSquareLighting.loaded ? ISLCommon::RuntimeLightDataExt::Get(a_lamp)->lighFormId : 0;
		const auto& at = a_lamp->world.translate;
		auto& lamp = Find(a_lamp, at, record);
		if (!lamp.seen) {
			lamp.spell = IsSpell(a_lamp, record);
			const auto* owner = a_lamp->GetUserData();
			lamp.owner = owner ? owner->GetFormID() : 0;
		}
		Take(a_light, lamp, at);
	}

	void TurnDown(LightLimitFix::LightData& a_light, const void* a_id, const RE::NiPoint3& a_at, bool a_spell)
	{
		if (!Day() || !a_id)
			return;
		Watch watch;
		auto& lamp = Find(a_id, a_at, 0);
		lamp.spell = a_spell;
		Take(a_light, lamp, a_at);
	}
}
