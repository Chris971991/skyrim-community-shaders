#include "Dovakarn/ShadowGroups.h"

#include "Dovakarn/FarCascadeCache.h"
#include "Dovakarn/GpuParts.h"
#include "Dovakarn/ShadowSchedule.h"
#include "DovakarnShadows.h"
#include "Globals.h"
#include "State.h"

// Dovakarn (GPL-3.0, 2026-12-22). See ShadowGroups.h.

namespace DovakarnShadows::Groups
{
	namespace
	{
		constexpr uint32_t kLogFrames = 300;
		constexpr double kLogMs = 10000;  // ... or after this long, when the frames are slow
		constexpr size_t kGroups = static_cast<size_t>(Group::Count);
		constexpr const char* kNames[kGroups] = {
			"everything else", "world cull set-up and waits", "sun near gather", "sun far gather", "focus gather",
			"local lights set-up", "local lights gather", "sun pre-pass draw", "sun near draw", "sun far draw", "focus draw",
			"local lights draw", "shadow maps other", "depth pre-pass", "shadow masks", "rain height map",
			"skylighting height map", "lit scene", "water, sky, post effects", "interface", "present", "game update"
		};
		constexpr const char* kTypeNames[kTypes] = {
			"no shader", "Grass", "Sky", "Water", "BloodSplatter", "ImageSpace", "Lighting", "Effect", "Utility", "DistantTree", "Particle", "other"
		};
		static_assert(static_cast<uint32_t>(RE::BSShader::Type::Utility) == 8 && static_cast<uint32_t>(RE::BSShader::Type::Particle) == 10);

		struct LightRow
		{
			const void* light = nullptr;
			RE::FormID ref = 0;
			float radius = 0;
			RE::NiPoint3 pos{};
			uint32_t faces = 0;
			uint64_t frames = 0, held = 0, drawn = 0, draws = 0, stillFrames = 0;
			int64_t gatherTicks = 0, drawTicks = 0;
		};

		// What the frame was: never summed together
		enum class Place : uint8_t
		{
			World,
			Menu,
			Loading
		};

		struct Sums
		{
			int64_t total = 0;
			int64_t ticks[kGroups]{};
			uint64_t draws[kGroups]{};
			uint64_t utilityDraws[kGroups]{};
			uint64_t typeTsc[kTypes]{};
			uint64_t typeDraws[kTypes]{};

			void Add(const Sums& a_o)
			{
				total += a_o.total;
				for (size_t i = 0; i < kGroups; ++i) {
					ticks[i] += a_o.ticks[i];
					draws[i] += a_o.draws[i];
					utilityDraws[i] += a_o.utilityDraws[i];
				}
				for (size_t i = 0; i < kTypes; ++i) {
					typeTsc[i] += a_o.typeTsc[i];
					typeDraws[i] += a_o.typeDraws[i];
				}
			}
		};

		int64_t ticks[kGroups]{};
		int64_t last = 0;
		uint32_t switches = 0;
		double toMs = 0;
		LightRow lights[12];

		// The frame going on
		int64_t frameStart = 0;
		bool partial = true;     // it began in the middle (the first one, and the one a switch changed in)
		bool worldSeen = false;  // its world was drawn
		DWORD owner = 0;         // the thread that renders
		uint32_t strangers = 0;  // Presents in a row that came from another
		std::atomic<bool> loadingSeen{ false };

		// The block going on: one kind of place only
		Sums sums;
		Sums worst;
		SYSTEMTIME worstAt{};
		std::string worstWhere;
		uint32_t frames = 0, over33 = 0, over100 = 0;
		uint64_t blockSwitches = 0;
		Place place = Place::World;
		const void* menu = nullptr;
		std::string menuName;

		// What the counting itself costs
		double drawNs = 0, switchNs = 0, logMs = 0;
		int64_t startTicks = 0;
		uint64_t startTsc = 0;

		LightRow* Row(const void* a_light)
		{
			LightRow* empty = nullptr;
			for (auto& r : lights) {
				if (r.light == a_light)
					return &r;
				if (!r.light && !empty)
					empty = &r;
			}
			if (empty)
				empty->light = a_light;
			return empty;
		}

		// The menu that has the player's attention, or null: always open ones (the HUD and its like) are part of the world
		const RE::IMenu* OpenMenu()
		{
			const auto* ui = globals::game::ui;
			if (!ui)
				return nullptr;
			const RE::IMenu* top = nullptr;
			for (const auto& m : ui->menuStack)
				if (m && !m->AlwaysOpen() && (m->PausesGame() || m->UsesMenuContext() || m->UsesCursor()))
					top = m.get();
			return top;
		}

		std::string NameOf(const RE::IMenu* a_menu)
		{
			if (auto* ui = globals::game::ui; ui && a_menu)
				for (const auto& [name, entry] : ui->menuMap)
					if (entry.menu.get() == a_menu)
						return name.c_str();
			return "no world drawn";
		}

		// Where the player stands: the inside's own name, or the location's (or the land's) with the spot
		std::string Where()
		{
			auto* player = RE::PlayerCharacter::GetSingleton();
			auto* cell = player ? player->GetParentCell() : nullptr;
			if (!cell)
				return "nowhere yet";
			const char* name = "";
			if (cell->IsInteriorCell()) {
				name = cell->GetFullName();
			} else {
				if (const auto* location = player->GetCurrentLocation())
					name = location->GetFullName();
				if (!name || !*name)
					if (const auto* land = player->GetWorldspace())
						name = land->GetFullName();
			}
			const auto p = player->GetPosition();
			return fmt::format("{} <{:.0f} {:.0f} {:.0f}>", (name && *name) ? name : "no name", p.x, p.y, p.z);
		}

		std::string PartRows(const Sums& a_s, double a_frames)
		{
			std::string rows;
			for (size_t i = 0; i < kGroups; ++i) {
				const double ms = a_s.ticks[i] * toMs / a_frames;
				if (a_s.draws[i] || ms >= 0.005)
					rows += fmt::format("\n    {:<28} {:7.3f} ms {:6.0f} draws ({:.0f} depth only)", kNames[i], ms, a_s.draws[i] / a_frames, a_s.utilityDraws[i] / a_frames);
			}
			return rows;
		}

		// The overlay's table. a_tscToMs: the time stamp counter against the performance counter, measured over the whole run
		std::string TypeRows(const Sums& a_s, double a_frames, double a_tscToMs)
		{
			std::string rows;
			for (size_t i = 0; i < kTypes; ++i)
				if (a_s.typeDraws[i])
					rows += fmt::format("\n    [{}] {:.3f} ms {:.0f} draws", kTypeNames[i], a_s.typeTsc[i] * a_tscToMs / a_frames, a_s.typeDraws[i] / a_frames);
			return rows;
		}

		void LogShadows()
		{
			for (const auto& r : lights) {
				if (!r.light || !r.frames)
					continue;
				const double lf = static_cast<double>(r.frames);
				logger::info("[Dovakarn shadows] local shadow light {:08X} at ({:.0f}, {:.0f}, {:.0f}) radius {:.0f}, {} face(s): {} frames, drawn {}, kept {}, "
							 "nothing moving in {}; a frame: gather {:.3f} ms, draw {:.3f} ms, {:.0f} draws",
					r.ref, r.pos.x, r.pos.y, r.pos.z, r.radius, r.faces, r.frames, r.drawn, r.held, r.stillFrames,
					r.gatherTicks * toMs / lf, r.drawTicks * toMs / lf, r.draws / lf);
			}
			Schedule::LogStats();
			if (!settings.shadowCasters)
				FarCascadeCache::LogStats();  // (with the casters' own lines otherwise)
			std::fill(std::begin(lights), std::end(lights), LightRow{});
		}

		void Log()
		{
			const int64_t began = Ticks();
			const double f = static_cast<double>(frames);
			const uint64_t tsc = __rdtsc() - startTsc;
			const double tscToMs = tsc ? (began - startTicks) * toMs / static_cast<double>(tsc) : 0.0;
			const std::string where = place == Place::World ? "" : place == Place::Loading ? ", in a loading screen" : fmt::format(", in a menu ({})", menuName);
			double shadow = 0;
			uint64_t utility = 0, total = 0;
			for (size_t i = 0; i < kGroups; ++i) {
				utility += sums.utilityDraws[i];
				total += sums.draws[i];
				if (i >= static_cast<size_t>(Group::GatherNear) && i <= static_cast<size_t>(Group::MapLocal))
					shadow += sums.ticks[i] * toMs / f;
			}
			const double all = sums.total * toMs / f;
			logger::info("[Dovakarn shadows] frame parts over {} frames{}, main thread, a frame: {:.2f} ms ({:.1f} FPS), {:.0f} draws, {:.0f} depth only; "
						 "shadow maps {:.2f} ms{}",
				frames, where, all, all > 0 ? 1000.0 / all : 0.0, total / f, utility / f, shadow, PartRows(sums, f));
			logger::info("[Dovakarn frame] shader types over {} frames{}, at {} (the overlay's table: the time before each draw goes to its type):{}", frames, where, Where(), TypeRows(sums, f, tscToMs));
			logger::info("[Dovakarn frame] slowest of {} frames{}: {:.2f} ms at {:02}:{:02}:{:02}.{:03}, at {}; over 33 ms {}, over 100 ms {}{}{}", frames, where, worst.total * toMs,
				worstAt.wHour, worstAt.wMinute, worstAt.wSecond, worstAt.wMilliseconds, worstWhere, over33, over100, PartRows(worst, 1.0), TypeRows(worst, 1.0, tscToMs));
			logger::info("[Dovakarn frame] the counting itself: about {:.3f} ms a frame ({:.0f} draws at {:.0f} ns, {:.0f} part changes at {:.0f} ns); the last block took {:.2f} ms to write (in no frame's numbers)",
				(total / f * drawNs + blockSwitches / f * switchNs) / 1e6, total / f, drawNs, blockSwitches / f, switchNs, logMs);
			if (place == Place::World)
				LogShadows();
			Gpu::Log(where, Where());
			logMs = (Ticks() - began) * toMs;
		}
	}

	int64_t Ticks()
	{
		LARGE_INTEGER t;
		QueryPerformanceCounter(&t);
		return t.QuadPart;
	}

	void Switch(Group a_to)
	{
		const int64_t now = Ticks();
		ticks[static_cast<size_t>(current)] += now - last;
		last = now;
		current = a_to;
		++switches;
		Gpu::Part(a_to);
	}

	namespace
	{
		void ClearFrame()
		{
			std::fill(std::begin(ticks), std::end(ticks), 0ll);
			std::fill(std::begin(draws), std::end(draws), 0u);
			std::fill(std::begin(utilityDraws), std::end(utilityDraws), 0u);
			std::fill(std::begin(typeDraws), std::end(typeDraws), 0u);
			std::fill(std::begin(typeTsc), std::end(typeTsc), 0ull);
			lastDraw = 0;
			switches = 0;
			worldSeen = false;
			frameStart = last = Ticks();
		}

		void ClearBlock()
		{
			sums = Sums{};
			worst = Sums{};
			frames = over33 = over100 = 0;
			blockSwitches = 0;
			Gpu::Clear();
		}

		// What one draw and one change of part cost on this PC, counters warm: said beside the numbers
		void Calibrate()
		{
			LARGE_INTEGER f;
			QueryPerformanceFrequency(&f);
			toMs = 1000.0 / static_cast<double>(f.QuadPart);
			startTicks = Ticks();
			startTsc = __rdtsc();
			constexpr uint32_t kTries = 4096;
			int64_t t = Ticks();
			for (uint32_t i = 0; i < kTries; ++i)
				CountDraw(6 + (i & 3));
			drawNs = (Ticks() - t) * toMs * 1e6 / kTries;
			t = Ticks();
			const Group was = current;
			for (uint32_t i = 0; i < kTries; ++i)
				Switch((i & 1) ? Group::World : Group::Rest);
			switchNs = (Ticks() - t) * toMs * 1e6 / kTries;
			current = was;
		}

		void EndFrame()
		{
			Sums frame;
			frame.total = last - frameStart;
			for (size_t i = 0; i < kGroups; ++i) {
				frame.ticks[i] = ticks[i];
				frame.draws[i] = draws[i];
				frame.utilityDraws[i] = utilityDraws[i];
			}
			for (size_t i = 0; i < kTypes; ++i) {
				frame.typeTsc[i] = typeTsc[i];
				frame.typeDraws[i] = typeDraws[i];
			}
			const bool load = loadingSeen.exchange(false, std::memory_order_relaxed) || globals::state->isLoadingMenuOpen || globals::state->isMainMenuOpen;
			const RE::IMenu* open = load ? nullptr : OpenMenu();
			const Place here = load ? Place::Loading : (open || !worldSeen) ? Place::Menu : Place::World;
			if (frames && (here != place || open != menu)) {
				Log();
				ClearBlock();
			}
			if (!frames) {
				place = here;
				menu = open;
				menuName = here == Place::Menu ? NameOf(open) : std::string{};
			}
			sums.Add(frame);
			frames++;
			blockSwitches += switches;
			const double ms = frame.total * toMs;
			over33 += ms > 33.0;
			over100 += ms > 100.0;
			if (frame.total > worst.total) {
				worst = frame;
				GetLocalTime(&worstAt);
				worstWhere = Where();
			}
			if (frames >= kLogFrames || sums.total * toMs >= kLogMs) {
				Log();
				ClearBlock();
			}
		}
	}

	void Reset()
	{
		Gpu::Forget();
		ClearBlock();
		ClearFrame();
		std::fill(std::begin(lights), std::end(lights), LightRow{});
		partial = true;
	}

	namespace
	{
		// BSGraphics::Renderer::End, which calls Present: a frame limiter (SSE Display Tweaks) waits between the two, and that
		// wait is Present's, not the interface's. Hooked the first time frames are measured, so never in a player's game.
		struct Renderer_End
		{
			static void thunk(void* a_renderer)
			{
				PresentStart();
				func(a_renderer);
			}
			static inline REL::Relocation<decltype(thunk)> func;
		};
		void HookEnd()
		{
			static const bool once = [] {
				stl::detour_thunk<Renderer_End>(REL::RelocationID(75461, 77246));
				return true;
			}();
			(void)once;
		}
	}

	void FrameStart()
	{
		if (!settings.shadowStats) {
			active = false;
			return;
		}
		if (!active)
			return;  // from the next Present on
		if (owner != GetCurrentThreadId()) {
			owner = GetCurrentThreadId();  // (the world is drawn by the thread whose frames these are)
			Reset();
		}
		worldSeen = true;
		Switch(Group::Rest);
	}

	void SceneDone()
	{
		if (active)
			Switch(Group::AfterScene);
	}

	void InterfaceStart()
	{
		if (active && GetCurrentThreadId() == owner)
			Switch(Group::Interface);
	}

	void PresentStart()
	{
		if (active && GetCurrentThreadId() == owner)
			Switch(Group::Present);
	}

	void PresentDone()
	{
		if (!settings.shadowStats) {
			if (active || Gpu::Going())
				Gpu::Forget();
			active = false;
			return;
		}
		if (!active) {
			HookEnd();
			owner = GetCurrentThreadId();
			Calibrate();
			Reset();
			current = Group::GameUpdate;
			active = true;
			return;
		}
		if (GetCurrentThreadId() != owner) {
			// Another thread keeps the picture going: a loading screen. Not when the world is drawn between them: then it is
			// that thread that ends the frames
			if (!worldSeen)
				loadingSeen.store(true, std::memory_order_relaxed);
			else if (++strangers >= 30) {
				logger::warn("[Dovakarn frame] the world is drawn by one thread and shown by another: what frames go on cannot be told");
				settings.shadowStats = false;
			}
			return;
		}
		strangers = 0;
		Gpu::FrameEnd((ticks[static_cast<size_t>(Group::Present)] + (current == Group::Present ? Ticks() - last : 0)) * toMs);
		Switch(Group::GameUpdate);
		if (!partial)
			EndFrame();
		partial = false;
		ClearFrame();
		Gpu::FrameBegin();
	}

	void LocalGathered(const void* a_light, int64_t a_ticks, bool a_held)
	{
		if (auto* r = Row(a_light)) {
			r->frames++;
			r->gatherTicks += a_ticks;
			if (a_held)
				r->held++;
		}
	}

	void LocalDrawn(RE::BSShadowLight* a_light, int64_t a_ticks, uint32_t a_draws, uint32_t a_faces, bool a_still)
	{
		if (auto* r = Row(a_light)) {
			r->drawn++;
			r->drawTicks += a_ticks;
			r->draws += a_draws;
			r->faces = a_faces;
			if (a_still)
				r->stillFrames++;
			if (auto* ni = a_light->light.get()) {
				r->pos = ni->world.translate;
				r->radius = ni->GetLightRuntimeData().radius.x;
				const auto* ref = ni->GetUserData();
				r->ref = ref ? ref->GetFormID() : 0;
			}
		}
	}
}
