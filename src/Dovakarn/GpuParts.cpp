#include "Dovakarn/GpuParts.h"

#include "Dovakarn/FarOnce.h"
#include "Dovakarn/GpuTimeline.h"
#include "Dovakarn/KeepBusy.h"
#include "DovakarnShadows.h"
#include "Globals.h"
#include "State.h"

#include <unordered_map>

// Dovakarn (GPL-3.0, 2026-12-23). See GpuParts.h.

namespace DovakarnShadows::Gpu
{
	namespace
	{
		constexpr uint32_t kKinds = static_cast<uint32_t>(Kind::Count);
		constexpr uint32_t kGroups = static_cast<uint32_t>(Groups::Group::Count);
		constexpr uint32_t kFixed = kGroups * kKinds;  // part = group * kKinds + kind; from here on the named ones
		constexpr uint32_t kMostNames = 192;
		constexpr uint32_t kLoad = kFixed + kMostNames;  // CardFull's own work, never in a sum
		constexpr uint32_t kParts = kLoad + 1;
		constexpr double kHeldMs = 1.0;  // the main thread stood this long in Present: the card was the slower of the two
		constexpr uint32_t kDepth = 8;

		constexpr const char* kKindNames[kKinds] = {
			"set-up, copies", "grass", "far land", "far rocks and buildings", "far trees and flat grass", "far trees, one flat card", "ground", "trees and plants",
			"people and creatures", "things", "effects", "water", "sky", "particles", "full screen", "other"
		};
		constexpr const char* kGroupNames[kGroups] = {
			"everything else", "world cull set-up", "sun near gather", "sun far gather", "focus gather", "local lights set-up", "local lights gather",
			"sun pre-pass", "sun near shadows", "sun far shadows", "focus shadows", "local light shadows", "shadow maps other", "depth pre-pass",
			"shadow masks", "rain height map", "skylighting height map", "lit scene", "after the scene", "interface", "present", "reflection picture"
		};
		static_assert(static_cast<uint32_t>(Groups::Group::GameUpdate) == kGroups - 1);  // (its only draws are the picture water reflects)

		Timeline timeline;
		Timeline::Frame frame;
		DWORD owner = 0;
		bool hooked = false;
		bool counting = false;  // [Perf] CardCounts=1: triangles and shaded dots too
		bool keepBusy = false;  // [Perf] CardFull=1: work of its own, so that the card never waits (KeepBusy.h)
		KeepBusy busy;
		uint32_t loadGroups = 0;  // the frame going on
		uint32_t seenRereads = UINT32_MAX;
		uint64_t epoch = 1;

		Kind passKind = Kind::Other;
		uint32_t going = UINT32_MAX;
		uint32_t stack[kDepth]{};
		uint32_t depth = 0;

		struct Name
		{
			std::string text;
			bool screen;  // one of Skyrim's full-screen steps, not a pass of Community Shaders
		};
		std::vector<Name> names;
		std::unordered_map<std::string, uint32_t> byName;
		std::unordered_map<const void*, uint32_t> byShader;

		uint32_t draws[kParts]{};  // the frame going on

		struct Sums
		{
			double ms[kParts]{};
			uint64_t triangles[kParts]{};
			uint64_t dots[kParts]{};
			double total = 0, load = 0;
			uint64_t frames = 0, marks = 0, left = 0;
		};
		Sums sums[2];  // [1]: the frames the card held up
		uint64_t blockDraws[kParts]{};
		uint32_t blockFrames = 0, unclear = 0, leftOut = 0;

		constexpr uint32_t Fixed(Groups::Group a_group, Kind a_kind)
		{
			return static_cast<uint32_t>(a_group) * kKinds + static_cast<uint32_t>(a_kind);
		}

		uint32_t Named(const std::string& a_name, bool a_screen)
		{
			if (const auto it = byName.find(a_name); it != byName.end())
				return it->second;
			if (names.size() >= kMostNames)
				return Fixed(Groups::Group::Rest, Kind::Other);
			const uint32_t part = kFixed + static_cast<uint32_t>(names.size());
			names.push_back({ a_name, a_screen });
			byName.emplace(a_name, part);
			return part;
		}

		// A full-screen step of Skyrim's, by its shader's own name (ISHDR..., ISTemporalAA ...). Only what every BSShader has may be read here: the
		// sun's lens flare counts as ImageSpace too, and it is no BSImagespaceShader (crash of 23/12/2026, 19:00:28, on originalShaderName).
		uint32_t ScreenPart()
		{
			const auto* shader = globals::state->currentShader;
			if (!shader || GetCurrentThreadId() != owner)
				return Fixed(Groups::current, Kind::FullScreen);
			if (const auto it = byShader.find(shader); it != byShader.end())
				return it->second;
			const char* name = shader->fxpFilename;
			const uint32_t part = name && *name ? Named(name, true) : Fixed(Groups::current, Kind::FullScreen);
			byShader.emplace(shader, part);
			return part;
		}

		Kind KindOf(const RE::BSRenderPass* a_pass)
		{
			using Flag = RE::BSShaderProperty::EShaderPropertyFlag;
			const auto* property = a_pass ? a_pass->shaderProperty : nullptr;
			if (!property || !a_pass->geometry)
				return Kind::Other;
			const auto& flags = property->flags;
			const auto& shape = a_pass->geometry->GetGeometryRuntimeData();
			if (flags.any(Flag::kLODLandscape))
				return Kind::FarLand;
			if (flags.any(Flag::kLODObjects) || flags.any(Flag::kHDLODObjects))
				return Kind::FarObjects;
			if (DovakarnFarOnce::OfFarBlock(a_pass->geometry))
				return Kind::FarPlants;
			if (shape.skinInstance)
				return Kind::People;
			if (flags.any(Flag::kMultiTextureLandscape))
				return Kind::Ground;
			if (flags.any(Flag::kTreeAnim))
				return Kind::Plants;
			return Kind::Things;
		}

		// The pass whose draw comes next: Lighting (the lit scene) and Utility (every depth-only draw) say what it shows
		struct Lighting_SetupGeometry
		{
			static void thunk(RE::BSShader* a_shader, RE::BSRenderPass* a_pass, uint32_t a_flags)
			{
				if (Groups::active)
					passKind = KindOf(a_pass);
				func(a_shader, a_pass, a_flags);
			}
			static inline REL::Relocation<decltype(thunk)> func;
		};
		struct Utility_SetupGeometry
		{
			static void thunk(RE::BSShader* a_shader, RE::BSRenderPass* a_pass, uint32_t a_flags)
			{
				if (Groups::active)
					passKind = KindOf(a_pass);
				func(a_shader, a_pass, a_flags);
			}
			static inline REL::Relocation<decltype(thunk)> func;
		};

		void Go(uint32_t a_part)
		{
			// (a loading screen is drawn by another thread: the card's work list is not ours then)
			if (GetCurrentThreadId() != owner || globals::state->isLoadingMenuOpen)
				return;
			going = a_part;
			timeline.Mark(a_part);
		}

		std::string Text(uint32_t a_part)
		{
			if (a_part >= kFixed)
				return names[a_part - kFixed].text;
			return fmt::format("{}: {}", kGroupNames[a_part / kKinds], kKindNames[a_part % kKinds]);
		}
	}

	void Draw(uint32_t a_type)
	{
		using Type = RE::BSShader::Type;
		uint32_t part;
		if (depth) {
			part = stack[(depth <= kDepth ? depth : kDepth) - 1];
		} else {
			Kind kind = Kind::Other;
			switch (static_cast<Type>(a_type)) {
			case Type::Grass:
				kind = Kind::Grass;
				break;
			case Type::Sky:
				kind = Kind::Sky;
				break;
			case Type::Water:
				kind = Kind::Water;
				break;
			case Type::BloodSplatter:
			case Type::Effect:
				kind = Kind::Effects;
				break;
			case Type::Lighting:
				kind = passKind;
				break;
			case Type::Utility:
				kind = Groups::current == Groups::Group::ShadowMasks ? Kind::FullScreen : passKind;
				break;
			case Type::DistantTree:
				kind = Kind::FarFlat;
				break;
			case Type::Particle:
				kind = Kind::Particles;
				break;
			default:
				break;
			}
			part = a_type == static_cast<uint32_t>(Type::ImageSpace) ? ScreenPart() : Fixed(Groups::current, kind);
		}
		if (part != going)
			Go(part);
		++draws[part];
	}

	void Part(Groups::Group a_group)
	{
		passKind = Kind::Other;  // what the last part drew says nothing about this one (the light shafts' volume read as "people and creatures")
		if (!depth)
			Go(Fixed(a_group, Kind::None));
	}

	void Begin(const std::string& a_name)
	{
		if (GetCurrentThreadId() != owner)
			return;
		const uint32_t part = Named(a_name, false);
		if (depth < kDepth)
			stack[depth] = part;
		++depth;
		Go(part);
	}

	void End()
	{
		if (GetCurrentThreadId() != owner || !depth)
			return;
		--depth;
		Go(depth ? stack[(depth <= kDepth ? depth : kDepth) - 1] : Fixed(Groups::current, Kind::None));
	}

	void FrameEnd(double a_waitedMs)
	{
		if (keepBusy)
			busy.size.Waited(a_waitedMs);
		if (timeline.Recording()) {
			timeline.End((a_waitedMs >= kHeldMs ? 1u : 0u) | loadGroups << 1);
			for (uint32_t i = 0; i < kParts; ++i)
				blockDraws[i] += draws[i];
			++blockFrames;
		}
		while (timeline.Take(frame)) {
			if (frame.tag != epoch)
				continue;
			if (frame.spans.empty()) {
				++unclear;
				continue;
			}
			auto& s = sums[frame.extra & 1];
			for (const auto& span : frame.spans) {
				if (span.part >= kParts)
					continue;
				if (span.part == kLoad) {
					busy.size.Took(frame.extra >> 1, span.ms);
					s.load += span.ms;
					s.total -= span.ms;
					continue;
				}
				s.ms[span.part] += span.ms;
				s.triangles[span.part] += span.triangles;
				s.dots[span.part] += span.dots;
			}
			s.total += frame.ms;
			s.marks += frame.marks;
			s.left += frame.left;
			++s.frames;
		}
	}

	void FrameBegin()
	{
		owner = GetCurrentThreadId();
		depth = 0;
		std::fill(std::begin(draws), std::end(draws), 0u);
		if (!hooked) {
			hooked = true;
			timeline.Start(globals::d3d::device, globals::d3d::context);
			stl::write_vfunc<0x6, Lighting_SetupGeometry>(RE::VTABLE_BSLightingShader[0]);
			stl::write_vfunc<0x6, Utility_SetupGeometry>(RE::VTABLE_BSUtilityShader[0]);
		}
		if (seenRereads != rereads) {
			seenRereads = rereads;
			counting = Reader::Whole(kIniPath, "CardCounts", 0) != 0;
			keepBusy = Reader::Whole(kIniPath, "CardFull", 0) != 0;
			busy.size.Reset();
		}
		loadGroups = 0;
		if (globals::state->isLoadingMenuOpen)
			return;
		going = Fixed(Groups::current, Kind::None);
		if (!timeline.Begin(keepBusy ? kLoad : going, epoch, counting))
			++leftOut;
		if (keepBusy) {
			loadGroups = busy.Load(globals::d3d::device, globals::d3d::context);
			timeline.Mark(going);
		}
	}

	void Forget()
	{
		timeline.End(0);
		++epoch;
	}

	bool Going()
	{
		return timeline.Recording();
	}

	void Clear()
	{
		++epoch;
		for (auto& s : sums)
			s = Sums{};
		std::fill(std::begin(blockDraws), std::end(blockDraws), 0ull);
		blockFrames = unclear = leftOut = 0;
	}

	void Log(const std::string& a_what, const std::string& a_where)
	{
		const uint64_t held = sums[1].frames, all = held + sums[0].frames;
		if (!all || !blockFrames)
			return;
		// Where the card had to wait for its work, that wait lies in the parts too. So the frames it held up, when they are most of them.
		const bool full = held * 2 >= all;
		const auto& s = sums[full];
		const double f = static_cast<double>(s.frames), drawn = static_cast<double>(blockFrames);

		double kinds[kKinds]{}, passes = 0, screen = 0;
		std::vector<uint32_t> order;
		for (uint32_t i = 0; i < kLoad; ++i) {
			if (s.ms[i] / f < 0.005 && !blockDraws[i])
				continue;
			order.push_back(i);
			if (i < kFixed)
				kinds[i % kKinds] += s.ms[i] / f;
			else
				(names[i - kFixed].screen ? screen : passes) += s.ms[i] / f;
		}
		std::ranges::stable_sort(order, [&](uint32_t a, uint32_t b) { return s.ms[a] > s.ms[b]; });

		std::string rows;
		for (const uint32_t i : order) {
			rows += fmt::format("\n    {:<48} {:7.3f} ms {:6.0f} draws", Text(i), s.ms[i] / f, blockDraws[i] / drawn);
			if (counting)
				rows += fmt::format(" {:8.3f} million triangles {:8.3f} million dots", s.triangles[i] / f / 1e6, s.dots[i] / f / 1e6);
		}
		std::string together;
		for (uint32_t k = 1; k < kKinds; ++k)
			if (kinds[k] >= 0.005)
				together += fmt::format("{} {:.2f}, ", kKindNames[k], kinds[k]);
		logger::info("[Dovakarn card] the card's own time over {} frames{}, at {}: {:.2f} ms a frame; in {} of {} frames the main thread waited in Present, for the card or a frame cap{}; "
					 "together: {}Community Shaders' passes {:.2f}, full-screen steps {:.2f}, set-up and copies {:.2f}; {:.0f} marks a frame{}{}{}{}{}",
			s.frames, a_what, a_where, s.total / f, held, all, full ? " (only those are counted)" : ": THE CARD ALSO WAITED, and its waits lie in these numbers ([Perf] CardFull=1 takes them out)", together, passes, screen, kinds[0],
			s.marks / f, s.left ? fmt::format(", {} found no room", s.left) : "", unclear ? fmt::format(", {} frames unclear", unclear) : "", leftOut ? fmt::format(", {} frames left out", leftOut) : "",
			s.load > 0 ? fmt::format(", kept busy on purpose with {:.2f} ms a frame that is left out here (CardFull=1: no reading of frames a second)", s.load / f) : "", rows);
	}
}
