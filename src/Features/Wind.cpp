#include "Features/Wind.h"

// Dovakarn fork of Community Shaders (GPL-3.0 with the Modding and Linking exceptions): see Features/Wind.h for what
// this is, where the idea comes from and its switches.
//
// Everything a gust needs is known on this PC already: the sky's wind, the cone a shout sends out, an explosion, and the
// dragons near the player. Nothing is asked of the server; SkyrimPlatform has its clock, by which the weather's gusts are at
// the same place in every game (SharedSky below).

#include "Buffer.h"
#include "Dovakarn/ClothWindFsmp.h"
#include "DovakarnShadows.h"
#include "Features/ScreenSpaceGI.h"
#include "Globals.h"
#include "ShaderCache.h"
#include "State.h"
#include "Utils/Game.h"

#include "RE/B/bhkPickData.h"

namespace
{
	constexpr UINT kSlot = 13;
	constexpr float kDragonReach = 12000;  // units from the camera
	constexpr std::size_t kMaxDragons = 2;

	constexpr float kClothReach = 3000;  // Faster HDT-SMP moves nobody's cloth further from the camera (its configs.json)
	constexpr float kFeelEvery = 0.2f;   // seconds between two rays for the wind at the same person
	constexpr float kNeverFelt = 1000;   // of somebody who only just came
	constexpr float kClearOfBody = 40;   // units: past the capsule somebody walks in, and what they carry

	DovakarnWind::Vec3 ToVec(const RE::NiPoint3& a) { return { a.x, a.y, a.z }; }

	// The game's folder must hold all of it: a shader compiled without its wind half would be kept for good
	constexpr const wchar_t* kFiles[] = { L"Data/Shaders/Wind/Wind.hlsli", L"Data/Shaders/RunGrassWind.hlsl", L"Data/Shaders/LightingWind.hlsl",
		L"Data/Shaders/UtilityWind.hlsl" };

	// SkyrimPlatform's DovakarnSharedWind (skyrp SharedWeather.cpp), the same struct there. Without it, an older one or a game that
	// is not on the server, the gusts run on by themselves as before
	struct SharedWindData
	{
		uint32_t size;
		float speed, angle, speedBefore, angleBefore, lasts;
		double began, seconds;
	};
	static_assert(sizeof(SharedWindData) == 40);

	bool SharedSky(SharedWindData& a_out)
	{
		using ask_t = bool (*)(SharedWindData*);
		static const auto ask = [] {
			const auto plugin = GetModuleHandleW(L"SkyrimPlatformImpl.dll");
			const auto found = plugin ? reinterpret_cast<ask_t>(GetProcAddress(plugin, "DovakarnSharedWind")) : nullptr;
			logger::info("[Dovakarn wind] {}", found ? "the weather's gusts follow the server's clock" : "the weather's gusts run on this game's own clock");
			return found;
		}();
		a_out = { sizeof(SharedWindData) };
		return ask && ask(&a_out);
	}

	bool Contains(const char* a_text, std::string_view a_part)
	{
		return a_text && std::string_view(a_text).find(a_part) != std::string_view::npos;
	}
}

Wind::Switches Wind::Read()
{
	const auto get = [](const char* a_key, int a_default) {
		return static_cast<int>(GetPrivateProfileIntA("Wind", a_key, a_default, DovakarnShadows::kIniPath));
	};
	// The player's own file, else the server's, else the default; nonsense is the default too
	const auto number = [](const char* a_key, float a_default, float a_min, float a_max) {
		for (const char* path : { DovakarnShadows::kIniPath, DovakarnShadows::kServerIniPath }) {
			char text[32]{};
			GetPrivateProfileStringA("Wind", a_key, "", text, sizeof(text), path);
			char* end = text;
			const float value = std::strtof(text, &end);
			if (end != text)
				return value >= a_min && value <= a_max ? value : a_default;
		}
		return a_default;
	};
	Switches read;
	read.enabled = get("Enabled", 0) != 0 && GetPrivateProfileIntA("Wind", "Enabled", 1, DovakarnShadows::kServerIniPath) != 0;
	read.strength = number("Strength", 1, 0, 2);
	read.reach = number("Reach", 6144, 500, 20000);
	read.fineGusts = number("FineGusts", 1, -1e6f, 1e6f) != 0;
	read.trees = number("Trees", 1, -1e6f, 1e6f) != 0;
	read.keptShadowsUpTo = number("KeptShadowsUpTo", 0.35f, 0, 100);
	read.cloth = number("Cloth", 1, 0, 3);
	read.log = get("Log", 0) != 0;
	read.testWind = get("TestWind", -1);
	read.testAngle = get("TestAngle", -1);
	read.testGust = get("TestGust", 0);
	return read;
}

void Wind::Take(const Switches& a_switches)
{
	switches = a_switches;
	const DovakarnWind::Tuning standard;
	field.tuning.leanPerWind = standard.leanPerWind * switches.strength;
	field.tuning.leanPerGust = standard.leanPerGust * switches.strength;
	field.tuning.reach = switches.reach;
	field.tuning.fineShare = switches.fineGusts ? standard.fineShare : 0;
	field.tuning.leaves = switches.trees;
	logger::info("[Dovakarn wind] {}: Strength={} Reach={} FineGusts={} Trees={} KeptShadowsUpTo={} Cloth={} Log={} TestWind={} TestAngle={} TestGust={}",
		switches.enabled ? "on" : "installed, off", switches.strength, switches.reach, switches.fineGusts, switches.trees, switches.keptShadowsUpTo,
		switches.cloth, switches.log, switches.testWind, switches.testAngle, switches.testGust);
}

void Wind::PostPostLoad()
{
	// Only called when Wind.ini is there and fits
	available = true;
	for (const auto* file : kFiles) {
		std::error_code ec;
		if (!std::filesystem::exists(file, ec)) {
			logger::warn("[Dovakarn wind] off: {} is not there", std::filesystem::path(file).string());
			available = false;
		}
	}
	Take(Read());
	loaded = available && switches.enabled;
	if (loaded)
		InstallHooks();
}

void Wind::PollSwitches()
{
	if (seenRereads == DovakarnShadows::rereads)
		return;
	seenRereads = DovakarnShadows::rereads;
	if (!available)
		return;
	Take(Read());
	pendingTest = switches.testGust;
	if (switches.enabled == loaded)
		return;

	loaded = switches.enabled;
	if (loaded) {
		InstallHooks();
	} else {
		ID3D11Buffer* none = nullptr;
		globals::d3d::context->VSSetConstantBuffers(kSlot, 1, &none);
		buffer.reset();
		DovakarnShadows::treesMove = false;
		DovakarnClothWind::Clear();
	}
	stillFor = 60;
	{
		std::lock_guard guard(lock);
		arrived.clear();
		dragonMoves.clear();
	}
	dragons.clear();
	field.Clear();
	testDragon = -1;
	cost = {};
	sinceSwitch = loaded ? 0.0f : -1.0f;
	quietFrames = 0;
	// The compiled shaders of these types were built the other way: they come back from the other way's cache files
	for (const auto type : { RE::BSShader::Type::Grass, RE::BSShader::Type::Lighting, RE::BSShader::Type::Utility }) {
		if (HasShaderDefine(type))
			globals::shaderCache->Clear(type);
	}
	globals::features::screenSpaceGI.ForgetWhileCompiling();
}

// Must cover every permutation whose code changes with WIND: all of the grass, and leaves (TREE_ANIM) of the lit and the
// depth shaders
bool Wind::ChangesShader(RE::BSShader::Type a_type, bool a_vertex, uint32_t a_descriptor) const
{
	if (!loaded || !a_vertex)
		return false;
	switch (a_type) {
	case RE::BSShader::Type::Grass:
		return true;
	case RE::BSShader::Type::Lighting:
		return ((a_descriptor >> 24) & 0x3F) == static_cast<uint32_t>(SIE::ShaderCache::LightingShaderTechniques::TreeAnim);
	case RE::BSShader::Type::Utility:
		return (a_descriptor & static_cast<uint32_t>(SIE::ShaderCache::UtilityShaderFlags::TreeAnim)) != 0;
	default:
		return false;
	}
}

void Wind::InstallHooks()
{
	static bool hooked = false;
	if (hooked)
		return;
	hooked = true;
	if (!REL::Module::IsAE()) {
		logger::info("[Dovakarn wind] shouts and explosions blow on game version 1.6 only; the weather and dragons do here too");
		return;
	}
	stl::write_vfunc<0xAB, ConeProjectile_UpdateImpl>(RE::VTABLE_ConeProjectile[0]);
	stl::write_vfunc<0xA3, Explosion_Update>(RE::VTABLE_Explosion[0]);
}

// A shout (or a breath) sends one cone projectile: its first step is the moment it leaves the mouth
std::uintptr_t Wind::ConeProjectile_UpdateImpl::thunk(RE::ConeProjectile* a_this, float a_delta)
{
	auto& wind = globals::features::wind;
	if (!wind.loaded)
		return func(a_this, a_delta);
	const float before = a_this->GetProjectileRuntimeData().distanceMoved;
	const RE::NiPoint3 origin = a_this->GetPosition();
	const auto result = func(a_this, a_delta);
	const auto& data = a_this->GetProjectileRuntimeData();
	if (before == 0 && data.distanceMoved > 0) {
		const auto* base = a_this->GetProjectileBase();
		if (base && base->data.range < 500)  // a trap's beam of light, a storm's own patches
			return result;
		RE::NiPoint3 direction = data.linearVelocity;
		if (direction.SqrLength() < 1) {
			const float pitch = a_this->GetAngleX(), yaw = a_this->GetAngleZ();
			direction = { std::sin(yaw) * std::cos(pitch), std::cos(yaw) * std::cos(pitch), -std::sin(pitch) };
		}
		const auto gust = DovakarnWind::ConeGust(ToVec(origin), ToVec(direction), data.range > 0 ? data.range : (base ? base->data.range : 0),
			base ? base->data.speed : 0, base ? base->data.coneSpread : 0);
		std::lock_guard guard(wind.lock);
		if (wind.arrived.size() < DovakarnWind::kMaxWaves)
			wind.arrived.emplace_back(gust, false);
	}
	return result;
}

std::uintptr_t Wind::Explosion_Update::thunk(RE::Explosion* a_this, float a_delta)
{
	auto& wind = globals::features::wind;
	if (!wind.loaded)
		return func(a_this, a_delta);
	const float before = a_this->GetExplosionRuntimeData().age;
	const auto result = func(a_this, a_delta);
	const auto& data = a_this->GetExplosionRuntimeData();
	// The small ones (a spell's spark on a wall) are not worth a gust
	if (before == 0 && data.age > 0 && data.radius >= 96) {
		const auto gust = DovakarnWind::BlastGust(ToVec(a_this->GetPosition()), data.radius);
		std::lock_guard guard(wind.lock);
		if (wind.arrived.size() < DovakarnWind::kMaxWaves)
			wind.arrived.emplace_back(gust, true);
	}
	return result;
}

// The dragon's own animations say when its wings beat and when it lands
RE::BSEventNotifyControl Wind::DragonEvents::ProcessEvent(const RE::BSAnimationGraphEvent* a_event, RE::BSTEventSource<RE::BSAnimationGraphEvent>*)
{
	auto& wind = globals::features::wind;
	if (!wind.loaded || !a_event || !a_event->holder)
		return RE::BSEventNotifyControl::kContinue;
	const char* tag = a_event->tag.c_str();
	int kind = -1;
	if (Contains(tag, "FlapThrustBegin") || Contains(tag, "NPCDragonWingFlap") || Contains(a_event->payload.c_str(), "NPCDragonWingFlap"))
		kind = 0;
	else if (Contains(tag, "DragonForcefulLandEffect") || Contains(tag, "FlightCrashLandStart"))
		kind = 2;
	else if (Contains(tag, "DragonLandEffect"))
		kind = 1;
	if (kind >= 0) {
		std::lock_guard guard(wind.lock);
		if (wind.dragonMoves.size() < 16)
			wind.dragonMoves.push_back({ a_event->holder->GetFormID(), kind });
	}
	return RE::BSEventNotifyControl::kContinue;
}

void Wind::UpdateDragons(float a_seconds, const RE::NiPoint3& a_camera)
{
	const auto reach = [&](const RE::NiPoint3& a_position) { return a_position.GetSquaredDistance(a_camera) < kDragonReach * kDragonReach; };

	sinceSearch += a_seconds;
	if (sinceSearch >= 0.5f) {
		sinceSearch = 0;
		if (dragons.size() < kMaxDragons) {
			if (const auto* lists = RE::ProcessLists::GetSingleton()) {
				for (const auto& handle : lists->highActorHandles) {
					const auto actor = handle.get();
					if (!actor || !actor->Is3DLoaded() || actor->IsDead() || !reach(actor->GetPosition()))
						continue;
					const auto id = actor->GetFormID();
					if (std::ranges::any_of(dragons, [&](const Dragon& a) { return a.id == id; }))
						continue;
					const auto* race = actor->GetRace();
					if (!race || !race->HasKeywordString("ActorTypeDragon"))
						continue;
					actor->AddAnimationGraphEventSink(&dragonEvents);
					dragons.push_back({ handle, id, actor->GetPosition(), {}, 0 });
					if (dragons.size() == kMaxDragons)
						break;
				}
			}
		}
	}

	std::vector<DragonMove> moves;
	{
		std::lock_guard guard(lock);
		moves.swap(dragonMoves);
	}

	std::erase_if(dragons, [&](Dragon& dragon) {
		const auto actor = dragon.handle.get();
		if (!actor || !actor->Is3DLoaded() || !reach(actor->GetPosition()) || actor->IsDead()) {
			if (actor)
				actor->RemoveAnimationGraphEventSink(&dragonEvents);
			return true;
		}
		const RE::NiPoint3 position = actor->GetPosition();
		if (a_seconds > 0) {
			const RE::NiPoint3 velocity = (position - dragon.position) / a_seconds;
			// Faster than any dragon flies: it was moved, not flown
			if (velocity.SqrLength() > 6000.0f * 6000.0f)
				dragon.velocity = {};
			else
				dragon.velocity += (velocity - dragon.velocity) * (1 - std::exp(-a_seconds / 0.2f));
			dragon.position = position;
			dragon.sinceBeat += a_seconds;
		}
		field.SetFlow(dragon.id, ToVec(position), ToVec(dragon.velocity));

		bool beat = false, quiet = false;
		for (const auto& move : moves) {
			if (move.id != dragon.id)
				continue;
			if (move.kind == 0)
				beat = true;
			else
				field.Add(DovakarnWind::Landing(ToVec(position), move.kind == 2)), ++cost.landings;
		}
		// A wing beat is told twice (the thrust and its sound); one hovering without a word still beats once a second
		const auto fly = actor->AsActorState()->GetFlyState();
		if (!beat && dragon.sinceBeat > 1.2f && (fly == RE::FLY_STATE::kHovering || fly == RE::FLY_STATE::kTakeOff || fly == RE::FLY_STATE::kLanding))
			beat = quiet = true;
		if (beat && dragon.sinceBeat > 0.35f) {
			++(quiet ? cost.quietBeats : cost.beats);
			dragon.sinceBeat = 0;
			field.Add(DovakarnWind::WingBeat(ToVec(position), ToVec(dragon.velocity)));
		}
		return false;
	});
}

std::span<const DovakarnWind::Wearer> Wind::FindWearers(float a_seconds, const RE::NiPoint3& a_camera, const DovakarnWind::GpuWind& a_wind)
{
	wearers.clear();
	++wearerFrame;
	const bool weather = a_wind.ambient[2] > 1e-3f;

	const auto add = [&](RE::Actor* a_actor) {
		if (wearers.size() == DovakarnWind::kMostWearers || !a_actor || !a_actor->Is3DLoaded())
			return;
		const auto* root = a_actor->Get3D(false);
		if (!root || root->world.translate.GetSquaredDistance(a_camera) > kClothReach * kClothReach)
			return;
		const RE::FormID id = a_actor->GetFormID();
		auto shelter = std::ranges::find(shelters, id, &Shelter::id);
		if (shelter == shelters.end())
			shelter = shelters.insert(shelters.end(), { id, 1, 1, wearerFrame, kNeverFelt });
		shelter->seen = wearerFrame;
		shelter->since += a_seconds;
		shelter->open += (shelter->towards - shelter->open) * (1 - std::exp(-a_seconds / 0.5f));
		// Column 1 of a root's turn is where the body faces, and not the way the player looks or a head is turned
		const float x = root->world.rotate.entry[0][1], y = root->world.rotate.entry[1][1], flat = std::hypot(x, y);
		const auto* state = a_actor->AsActorState();
		const bool stands = state->GetSitSleepState() == RE::SIT_SLEEP_STATE::kNormal && state->GetKnockState() == RE::KNOCK_STATE_ENUM::kNormal &&
		                    !state->IsSwimming() && !a_actor->IsOnMount() && !a_actor->IsDead();
		wearers.push_back({ ToVec(root->world.translate), flat > 1e-3f ? x / flat : 0, flat > 1e-3f ? y / flat : 1, weather ? shelter->open : 1, stands });
	};

	add(globals::game::player);
	if (const auto* lists = RE::ProcessLists::GetSingleton())
		for (const auto& handle : lists->highActorHandles)
			add(handle.get().get());
	std::erase_if(shelters, [&](const Shelter& a_shelter) { return a_shelter.seen != wearerFrame; });

	if (!weather || a_seconds <= 0)
		return wearers;
	// One ray a frame at most, and one for each of them a few times a second
	const auto longest = std::ranges::max_element(shelters, {}, &Shelter::since);
	if (longest == shelters.end() || longest->since < kFeelEvery)
		return wearers;
	const bool first = longest->since >= kNeverFelt;
	longest->since = 0;
	const auto* actor = RE::TESForm::LookupByID<RE::Actor>(longest->id);
	const auto* root = actor ? actor->Get3D(false) : nullptr;
	auto* tes = RE::TES::GetSingleton();
	if (!root || !tes)
		return wearers;

	// A ray against the wind from the chest, a little upwards so that a gentle hill is no wall. It starts clear of the body itself, and
	// only ground and what stands on it for good keeps the wind off: until 23/12/2026 whatever it met did, and somebody in the open
	// tundra stood in the lee of something that never was there
	const float scale = RE::bhkWorld::GetWorldScale();
	const RE::NiPoint3 against{ -a_wind.ambient[0], -a_wind.ambient[1], 0.2f };
	const RE::NiPoint3 from = root->world.translate + RE::NiPoint3{ 0, 0, 100 } + against * kClearOfBody;
	const RE::NiPoint3 to = from + against * (DovakarnWind::kLeeTo - kClearOfBody);
	RE::bhkPickData pick{};
	pick.rayInput.from = RE::hkVector4(from.x * scale, from.y * scale, from.z * scale, 0.0f);
	pick.rayInput.to = RE::hkVector4(to.x * scale, to.y * scale, to.z * scale, 0.0f);
	pick.rayInput.filterInfo.filter = static_cast<std::uint32_t>(RE::COL_LAYER::kPathPick);
	tes->Pick(pick);
	float wall = DovakarnWind::kLeeTo;
	if (const auto* hit = pick.rayOutput.rootCollidable) {
		const auto layer = hit->GetCollisionLayer();
		const bool stops = layer == RE::COL_LAYER::kStatic || layer == RE::COL_LAYER::kAnimStatic || layer == RE::COL_LAYER::kTransparent ||
		                   layer == RE::COL_LAYER::kTerrain || layer == RE::COL_LAYER::kGround;
		const float away = kClearOfBody + (wall - kClearOfBody) * std::clamp(pick.rayOutput.hitFraction, 0.0f, 1.0f);
		if (stops)
			wall = away;
		if (actor->IsPlayerRef())
			cost.rayLayer = std::to_underlying(layer), cost.rayAway = away;
	} else if (actor->IsPlayerRef()) {
		cost.rayLayer = -1;
	}
	longest->towards = DovakarnWind::OpenTo(wall);
	if (first)
		longest->open = longest->towards;
	return wearers;
}

// [Wind] TestGust: the same gust every time, for a picture with the switch off and on
void Wind::StartTest(int a_test, const RE::NiPoint3& a_camera)
{
	auto* player = globals::game::player;
	if (!player)
		return;
	const float yaw = player->GetAngleZ();
	const RE::NiPoint3 ahead{ std::sin(yaw), std::cos(yaw), 0 };
	const RE::NiPoint3 ground{ a_camera.x + ahead.x * 1500, a_camera.y + ahead.y * 1500, player->GetPositionZ() };
	switch (a_test) {
	case 1:
		field.Add(DovakarnWind::ConeGust(ToVec(a_camera), ToVec(ahead), 2800, 2100, 10));
		break;
	case 2:
		field.Add(DovakarnWind::BlastGust(ToVec(ground), 600));
		break;
	case 3:
		testDragon = 0;
		testVelocity = ahead * 1800;
		testStart = a_camera - ahead * 3600 + RE::NiPoint3{ 0, 0, 500 };
		break;
	case 4:
		field.Add(DovakarnWind::Landing(ToVec(ground), true));
		break;
	}
}

void Wind::Reset()
{
	LARGE_INTEGER start{};
	if (switches.log)
		QueryPerformanceCounter(&start);

	auto* ui = globals::game::ui;
	const auto* sky = globals::game::sky;
	// (State::Reset reads the open menus once a frame, after this; one frame old is soon enough)
	const bool loading = globals::state->isLoadingMenuOpen || globals::state->isMainMenuOpen;
	const bool paused = !ui || ui->GameIsPaused() || loading;
	const float seconds = paused || !globals::game::deltaTime ? 0.0f : *globals::game::deltaTime;
	const auto* playerCamera = RE::PlayerCamera::GetSingleton();
	const RE::NiPoint3 camera = playerCamera && playerCamera->cameraRoot ? playerCamera->cameraRoot->world.translate : Util::GetEyePosition();

	// Indoors the sky has no wind (its last value stays in it)
	const bool outside = sky && sky->mode == RE::Sky::Mode::kFull;
	float speed = outside ? sky->windSpeed : 0;
	float angle = sky ? sky->windAngle : 0;
	if (outside && switches.testWind >= 0)
		speed = std::min(switches.testWind, 100) / 100.0f;
	if (switches.testAngle >= 0)
		angle = switches.testAngle * DovakarnWind::kPi / 180;
	field.SetWeather(speed, angle);

	if (loading)
		field.Clear();  // the next place starts in its own wind, without the last one's gusts
	if (!paused) {
		if (pendingTest) {
			StartTest(pendingTest, camera);
			pendingTest = 0;
		}
		UpdateDragons(seconds, camera);
		if (testDragon >= 0) {
			const float was = testDragon;
			testDragon += seconds;
			const RE::NiPoint3 position = testStart + testVelocity * testDragon;
			field.SetFlow(0, ToVec(position), ToVec(testVelocity));
			if (std::floor(was / 0.9f) != std::floor(testDragon / 0.9f))
				field.Add(DovakarnWind::WingBeat(ToVec(position), ToVec(testVelocity)));
			if (testDragon > 5)
				testDragon = -1;
		}
	}
	{
		std::lock_guard guard(lock);
		for (const auto& [gust, blast] : arrived) {
			field.Add(gust);
			++(blast ? cost.blasts : cost.cones);
		}
		arrived.clear();
	}

	SharedWindData common;
	if (outside && !loading && switches.testWind < 0 && switches.testAngle < 0 && SharedSky(common))
		field.SetShared({ common.speed, common.angle, common.speedBefore, common.angleBefore, common.lasts, common.began, common.seconds });
	field.Step(seconds);
	DovakarnWind::GpuWind data;
	field.Fill(data, ToVec(camera));
	const bool cloth = switches.cloth > 0 && !loading;
	DovakarnClothWind::Publish(data, switches.cloth, cloth ? FindWearers(seconds, camera, data) : std::span<const DovakarnWind::Wearer>{}, switches.log);  // cloaks, where Faster HDT-SMP moves them
	// The far shadow map may be kept for seconds; not with crowns that swing (two seconds' grace, as every change draws it
	// again). Up to a wind of 0.35 (a clear day has 0.31) the push is no more than the game's own rustle, 5 or 6 units at
	// the tips, which that map leaves out for its seconds already
	const bool swing = switches.trees && switches.keptShadowsUpTo < 1 && (field.Wind() > switches.keptShadowsUpTo || field.Used() > 0);
	stillFor = swing ? 0 : stillFor + seconds;
	DovakarnShadows::treesMove = stillFor < 2;
	if (!buffer)
		buffer = std::make_unique<ConstantBuffer>(ConstantBufferDesc<DovakarnWind::GpuWind>(), "Wind::Buffer");
	buffer->Update(data);
	Bind();

	if (sinceSwitch >= 0) {
		// Half a second of frames without a shader being compiled: what the switch dropped is back
		sinceSwitch += globals::game::deltaTime ? *globals::game::deltaTime : 0.0f;
		quietFrames = globals::shaderCache->IsCompiling() ? 0 : quietFrames + 1;
		if (quietFrames >= 30) {
			logger::info("[Dovakarn wind] its shaders were ready {:.1f} s after it was turned on", sinceSwitch);
			sinceSwitch = -1;
		}
	}

	if (switches.log) {
		LARGE_INTEGER end, frequency;
		QueryPerformanceCounter(&end);
		QueryPerformanceFrequency(&frequency);
		const int64_t ticks = end.QuadPart - start.QuadPart;
		cost.ticks += ticks;
		cost.worst = std::max(cost.worst, ticks);
		cost.gusts = std::max(cost.gusts, field.Used());
		if (++cost.frames >= 600) {
			const double micro = 1e6 / static_cast<double>(frequency.QuadPart);
			logger::info("[Dovakarn wind] main thread {:.1f} microseconds a frame, worst {:.1f}; wind {:.2f} towards {:.0f} degrees (sky {:.2f}, {:.0f}); "
						 "most gusts at once {}, dragons {}; shouts {}, explosions {}, wing beats {} (and {} of a hover), landings {}; "
						 "upwind of the player: layer {} at {:.0f}",
				static_cast<double>(cost.ticks) * micro / cost.frames, static_cast<double>(cost.worst) * micro, field.Wind(),
				field.Angle() * 180 / DovakarnWind::kPi, sky ? sky->windSpeed : 0, sky ? sky->windAngle * 180 / DovakarnWind::kPi : 0, cost.gusts,
				dragons.size(), cost.cones, cost.blasts, cost.beats, cost.quietBeats, cost.landings, cost.rayLayer, cost.rayAway);
			cost = {};
		}
	}
}

void Wind::Bind() const
{
	if (!buffer)
		return;
	ID3D11Buffer* bound = buffer->CB();
	globals::d3d::context->VSSetConstantBuffers(kSlot, 1, &bound);
}
