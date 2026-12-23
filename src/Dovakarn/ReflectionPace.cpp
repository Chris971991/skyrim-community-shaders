// Dovakarn (GPL-3.0, 2026-12-23): the reflection picture's sides at a steady pace instead of two in every frame.
//
// What it is: outdoors Skyrim keeps a picture of the sky, the far land, far buildings and far trees round the player for
// water to reflect (six sides, 128 x 128 dots each with Community Shaders). TESWaterReflections::Update (AE 32160) draws two
// sides of it in every frame on the main thread: 480 to 860 draws a frame in Skyrim's towns, 1,800 with Epic's far land.
// With [Perf] ReflectionSides=N we draw N sides a second instead, never more than the engine's two a frame.
//
// Why not Skyrim's own fCubeMapRefreshRate: in a frame it skips, nothing calls the camera, so Community Shaders takes it
// that there is no picture (State::activeReflections stays false: DynamicCubemaps::Reset goes over to made-up reflections,
// and CloudShadows leaves its map unbound). Here the camera is called in every frame as always, only with no side to
// draw, so Deferred's hook still says "the picture is alive".
//
// Its hook sits outside Deferred's on the same function (it is put in later), so nothing of upstream's changes.

#include "Dovakarn/ReflectionPace.h"

#include "DovakarnShadows.h"
#include "Globals.h"
#include "State.h"

#include <array>
#include <bit>

namespace DovakarnReflections
{
	namespace
	{
		float perSecond = 0.0f;
		bool plant = false;
		uint32_t seenRereads = UINT32_MAX;

		// The player's own file; without the key there the server's, unless "Faster rendering" is off for this player
		void Read()
		{
			using DovakarnShadows::Reader;
			char value[32]{};
			float wanted = 0.0f;
			if (Reader::Named(DovakarnShadows::kIniPath, "ReflectionSides", value) ||
				(Reader::Whole(DovakarnShadows::kIniPath, "PrefetchNextPass", 1) != 0 && Reader::Named(DovakarnShadows::kServerIniPath, "ReflectionSides", value)))
				wanted = static_cast<float>(std::atof(value));
			if (!(wanted > 0.0f))
				wanted = 0.0f;
			else
				wanted = std::clamp(wanted, 6.0f, 600.0f);
			const bool wantedPlant = Reader::Whole(DovakarnShadows::kIniPath, "ReflectionPlant", 0) != 0;
			if (wanted != perSecond || wantedPlant != plant || seenRereads == UINT32_MAX)
				logger::info("[Dovakarn reflections] ReflectionSides={} a second{}{}", wanted, wanted > 0.0f ? "" : " (off: two a frame, as Skyrim does)",
					wantedPlant ? " ReflectionPlant=1: a fault planted for a test" : "");
			perSecond = wanted;
			plant = wantedPlant;
			seenRereads = DovakarnShadows::rereads;
		}

		double Now()
		{
			static const double toSeconds = [] {
				LARGE_INTEGER f;
				QueryPerformanceFrequency(&f);
				return 1.0 / static_cast<double>(f.QuadPart);
			}();
			LARGE_INTEGER t;
			QueryPerformanceCounter(&t);
			return static_cast<double>(t.QuadPart) * toSeconds;
		}

		// One camera for the outdoor picture; a second one (another kind of water) gets its own count
		struct Seen
		{
			const void* camera = nullptr;
			Pace pace{};
		};
		std::array<Seen, 4> cameras{};
		uint32_t oldest = 0;

		Pace& PaceOf(const void* a_camera)
		{
			for (auto& seen : cameras)
				if (seen.camera == a_camera)
					return seen.pace;
			auto& seen = cameras[oldest];
			oldest = (oldest + 1) % cameras.size();
			seen = { a_camera, {} };
			return seen.pace;
		}

		// For the log, with [Perf] ShadowStats
		uint32_t frames = 0, asked = 0, drawn = 0;
		void Count(uint32_t a_asked, uint32_t a_drawn, bool a_last)
		{
			asked += std::popcount(a_asked & 0x3Fu);
			drawn += std::popcount(a_drawn & 0x3Fu);
			frames += a_last;
			if (frames < 600)
				return;
			if (DovakarnShadows::settings.shadowStats)
				logger::info("[Dovakarn reflections] {} frames: Skyrim asked for {} sides, {} drawn", frames, asked, drawn);
			frames = asked = drawn = 0;
		}

		struct BSCubeMapCamera_RenderCubemap
		{
			static void thunk(RE::NiAVObject* a_camera, uint32_t a_sides, bool a_3, bool a_last, bool a_5)
			{
				if (seenRereads != DovakarnShadows::rereads)
					Read();
				const auto& at = a_camera->local.translate;
				const uint32_t sides = PaceOf(a_camera).Call(a_sides, a_last, Now(), at.x, at.y, at.z, perSecond);
				Count(a_sides, sides, a_last);
				func(a_camera, sides, a_3, a_last, a_5);  // with no side too: see the top, and the last call empties the camera's list
				if (plant && !sides)
					globals::state->activeReflections = false;  // what a skipped frame does: the flash of 19/10/2026, on purpose
			}
			static inline REL::Relocation<decltype(thunk)> func;
		};
	}

	void Install()
	{
		stl::write_vfunc<0x35, BSCubeMapCamera_RenderCubemap>(RE::VTABLE_BSCubeMapCamera[0]);
		Read();
	}
}
