#include "Dovakarn/ShadowGroups.h"

#include "Dovakarn/ShadowSchedule.h"
#include "DovakarnShadows.h"

// Dovakarn (GPL-3.0, 2026-12-22). See ShadowGroups.h.

namespace DovakarnShadows::Groups
{
	namespace
	{
		constexpr uint32_t kLogFrames = 300;
		constexpr size_t kGroups = static_cast<size_t>(Group::Count);
		constexpr const char* kNames[kGroups] = {
			"everything else", "world cull set-up and waits", "sun near gather", "sun far gather", "focus gather",
			"local lights set-up", "local lights gather", "sun pre-pass draw", "sun near draw", "sun far draw", "focus draw",
			"local lights draw", "shadow maps other", "depth pre-pass", "shadow masks", "rain height map",
			"skylighting height map", "lit scene"
		};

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

		int64_t ticks[kGroups]{};
		int64_t last = 0;
		int64_t windowStart = 0;
		uint32_t frames = 0;
		double toMs = 0;
		LightRow lights[12];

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

		void Log(int64_t a_now)
		{
			const double f = static_cast<double>(frames);
			double shadow = 0, all = 0;
			uint64_t utility = 0, total = 0;
			std::string rows;
			for (size_t i = 0; i < kGroups; ++i) {
				const double ms = ticks[i] * toMs / f;
				all += ms;
				utility += utilityDraws[i];
				total += draws[i];
				if (i >= static_cast<size_t>(Group::GatherNear) && i <= static_cast<size_t>(Group::MapLocal))
					shadow += ms;
				if (draws[i] || ms >= 0.005)
					rows += fmt::format("\n    {:<28} {:7.3f} ms {:6.0f} draws ({:.0f} depth only)", kNames[i], ms, draws[i] / f, utilityDraws[i] / f);
			}
			logger::info("[Dovakarn shadows] frame parts over {} frames, main thread, a frame: {:.2f} ms ({:.1f} FPS), {:.0f} draws, {:.0f} depth only; "
						 "shadow maps {:.2f} ms{}",
				frames, all, (a_now > windowStart) ? f * 1000.0 / ((a_now - windowStart) * toMs) : 0.0, total / f, utility / f, shadow, rows);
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
	}

	void Reset()
	{
		std::fill(std::begin(ticks), std::end(ticks), 0ll);
		std::fill(std::begin(draws), std::end(draws), 0u);
		std::fill(std::begin(utilityDraws), std::end(utilityDraws), 0u);
		std::fill(std::begin(lights), std::end(lights), LightRow{});
		frames = 0;
		last = windowStart = Ticks();
	}

	void FrameStart()
	{
		if (toMs == 0) {
			LARGE_INTEGER f;
			QueryPerformanceFrequency(&f);
			toMs = 1000.0 / static_cast<double>(f.QuadPart);
		}
		current = Group::Rest;
		if (!settings.shadowStats) {
			active = false;
			return;
		}
		if (!active) {
			active = true;
			Reset();
			return;
		}
		const int64_t now = Ticks();
		ticks[static_cast<size_t>(Group::Rest)] += now - last;
		last = now;
		if (++frames >= kLogFrames) {
			Log(now);
			Reset();
		}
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
