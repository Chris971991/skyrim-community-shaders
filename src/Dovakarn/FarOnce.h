#pragma once

// Dovakarn (GPL-3.0, 2026-12-23): the far world drawn once instead of twice. The rules only, nothing of the game in them
// (tools/dovakarn-tests/far-once.cpp tries them without it). What it is for and how it goes in: FarOnce.cpp.

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <vector>

namespace RE
{
	class BSGeometry;
}

namespace DovakarnFarOnce
{
	enum class Mode : uint8_t
	{
		Off,      // as Skyrim does: depth first, then the lit scene, both with everything
		Land,     // far land only in the lit scene
		Objects,  // and far rocks and buildings
		All,      // and the far blocks' trees, flat grass and everything else in them
		Count
	};

	// What a shape is, as the engine's own two functions look at it (BSLightingShaderProperty 0x2A and 0x2B, AE 106516 and 106517)
	struct Shape
	{
		uint64_t flags = 0;       // BSShaderProperty::flags
		uint16_t alphaFlags = 0;  // NiAlphaProperty's, 0 without one
		bool overlay = false;     // it has an effect of its own on top (effectData)
		float alpha = 1.0f;       // fade x material alpha: under 1 it is drawn through
		bool block = false;       // out of a far block (.bto): the generator's trees and grass have no far flag, only this
	};

	inline constexpr uint64_t kLand = 1ull << 33;                          // kLODLandscape
	inline constexpr uint64_t kObjects = (1ull << 34) | (1ull << 63);      // kLODObjects, kHDLODObjects
	inline constexpr uint64_t kDecals = (1ull << 26) | (1ull << 27);       // kDecal, kDynamicDecal
	inline constexpr uint64_t kRefracts = (1ull << 2) | (1ull << 15);      // kTempRefraction, kRefraction: never in the depth pass
	inline constexpr uint64_t kBlendsLate = 1ull << 54;                    // kNoTransparencyMultiSample: Terrain Blending draws those later, with "depth equal"
	inline constexpr uint64_t kTrees = 1ull << 61;                         // kTreeAnim: the engine has another group for those
	inline constexpr uint64_t kReceivesShadows = 1ull << 8;                // reads the shadow mask, which is made from the depth pass
	inline constexpr uint16_t kAlphaBlend = 1u << 0;
	inline constexpr uint16_t kAlphaTest = 1u << 9;
	// The alpha property the engine gives EVERY shape of a far block once it is loaded, solid rocks too (AE 0x1404fdcf0; threshold 128)
	inline constexpr uint16_t kBlockAlpha = 0x12EC;

	// The engine's marks on a lit pass (BSRenderPass::accumulationHint)
	inline constexpr uint8_t kMarkNone = 0;         // by its shader's number: drawn with "equal"
	inline constexpr uint8_t kMarkOwnDepth = 6;     // drawn last, with "test and write": needs no depth pass (Skyrim's far land)
	inline constexpr uint8_t kMarkEqualDepth = 7;   // drawn with "equal": shows only where the depth pass drew it (Skyrim's far objects)
	inline constexpr uint8_t kMarkPlain = 15;       // the same, for things without a far flag

	// A lit pass's number (BSRenderPass::passEnum) is this plus its shader's flags; the flag that has the lit shader cut the holes itself
	inline constexpr uint32_t kLitBase = 0x4800002D;
	inline constexpr uint32_t kCutsHoles = 1u << 20;

	// A shape of the far world that this mode draws once. Nothing that can change within a frame is asked here.
	inline bool Chosen(Mode a_mode, const Shape& a_shape)
	{
		if (a_mode == Mode::Off || (a_shape.flags & (kDecals | kRefracts | kBlendsLate | kTrees)) || (a_shape.alphaFlags & kAlphaBlend) || a_shape.overlay)
			return false;
		if (a_shape.flags & kLand)
			return true;
		if (a_shape.flags & kObjects)
			return a_mode >= Mode::Objects;
		return a_shape.block && !(a_shape.flags & kReceivesShadows) && a_mode >= Mode::All;
	}

	// Leave it out of the depth pass. Only while it is whole: a fading shape goes another way through the lit scene.
	inline bool LeaveOut(Mode a_mode, const Shape& a_shape)
	{
		return Chosen(a_mode, a_shape) && a_shape.alpha >= 1.0f;
	}

	// The mark a lit pass of this shape gets. Asked for every chosen shape, left out or not: "test and write" is right for both, "equal" would
	// lose one that was left out. Marks that test depth for themselves stay, and far land has the right one from the engine.
	inline uint8_t Mark(Mode a_mode, const Shape& a_shape, uint8_t a_mark)
	{
		const bool equal = a_mark == kMarkEqualDepth || a_mark == kMarkPlain || a_mark == kMarkNone;
		return equal && !(a_shape.flags & kLand) && Chosen(a_mode, a_shape) ? kMarkOwnDepth : a_mark;
	}

	// Its number: with an alpha test it was the depth pass that cut the holes (or found none), so the lit shader has to do it now. Far land
	// has none of that in the engine's own way without a depth pass, and no such shader.
	inline uint32_t Number(Mode a_mode, const Shape& a_shape, uint32_t a_number)
	{
		if ((a_shape.flags & kLand) || !(a_shape.alphaFlags & kAlphaTest) || !Chosen(a_mode, a_shape))
			return a_number;
		return ((a_number - kLitBase) | kCutsHoles) + kLitBase;
	}

	// The engine keeps passes from frame to frame. Is this one still ours though the shape is not chosen any more: it has to be made anew.
	inline bool Stale(Mode a_mode, const Shape& a_shape, uint8_t a_mark)
	{
		return a_mark == kMarkOwnDepth && !(a_shape.flags & kLand) && !Chosen(a_mode, a_shape);
	}

	// [Perf] FarTreesLook: the light through far leaves and the shade on flat far grass (the Look feature) are in the lit shader that cuts the
	// holes itself, and with a depth pass the engine asks for the other one: whole far trees never had them. This asks for that shader for the
	// far blocks' trees and flat grass while they are drawn twice as well; nothing else about their passes changes.
	inline constexpr uint32_t kPlainLit = 1;  // the only flags they have: other lit shaders have no such part in the look
	inline bool ForLook(Mode a_mode, const Shape& a_shape)
	{
		return !(a_shape.flags & (kLand | kObjects)) && (a_shape.alphaFlags & kAlphaTest) && a_shape.alpha >= 1.0f && Chosen(Mode::All, a_shape) && !Chosen(a_mode, a_shape);
	}
	inline uint32_t LookNumber(bool a_look, Mode a_mode, const Shape& a_shape, uint32_t a_number)
	{
		return a_look && a_number == kLitBase + kPlainLit && ForLook(a_mode, a_shape) ? kLitBase + (kPlainLit | kCutsHoles) : a_number;
	}
	// Switched off again: a kept pass that still has it is made anew
	inline bool LookStale(bool a_look, Mode a_mode, const Shape& a_shape, uint32_t a_number)
	{
		return !a_look && a_number == kLitBase + (kPlainLit | kCutsHoles) && ForLook(a_mode, a_shape);
	}

	// The threshold for the holes reaches the shaders only while the engine's switch for it is up (AE 77386: else it hands out 0, and nothing is
	// cut). The lists by shader raise it for their cut-out passes (AE 107642's step); the plain list these passes stand in never does, because
	// nothing in it needed it: far trees came out as solid cards. The engine raises it itself right after that list, so it can stay up.
	inline void CutHoles(bool& a_switch, uint32_t& a_changed)
	{
		constexpr uint32_t kSwitchChanged = 0x100;  // what the engine itself notes for it (AE 106583 + 0x1ED; 0x200 is the threshold's, CommonLib has the two names swapped)
		if (!a_switch) {
			a_switch = true;
			a_changed |= kSwitchChanged;
		}
	}

	// Near ones first: what is drawn once has no depth pass before it, so a far tree behind a hill would be lit for nothing when it comes first.
	// The engine's list goes by the scene's tree. Rings of a quarter farther each; within a ring the same shader together, as few changes as can be.
	inline uint32_t Ring(float a_nearest)
	{
		return a_nearest > 1024.0f ? 1 + static_cast<uint32_t>(std::min(std::log(a_nearest / 1024.0f) / std::log(1.25f), 60.0f)) : 0;
	}
	struct Place
	{
		uint32_t ring = 0, number = 0, was = 0;
		void* pass = nullptr;
		bool operator<(const Place& a) const { return ring != a.ring ? ring < a.ring : number != a.number ? number < a.number : was < a.was; }
	};
	// The engine's list from first to last (Pass: passGroupNext, passEnum), put in that order; a_nearest says how near a pass's shape comes
	template <class Pass, class Nearest>
	void NearFirst(Pass*& a_first, Pass*& a_last, std::vector<Place>& a_places, Nearest&& a_nearest)
	{
		a_places.clear();
		for (Pass* pass = a_first; pass; pass = pass->passGroupNext)
			a_places.push_back({ Ring(a_nearest(*pass)), pass->passEnum, static_cast<uint32_t>(a_places.size()), pass });
		if (a_places.size() < 2 || std::is_sorted(a_places.begin(), a_places.end()))
			return;
		std::sort(a_places.begin(), a_places.end());
		for (size_t i = 0; i + 1 < a_places.size(); ++i)
			static_cast<Pass*>(a_places[i].pass)->passGroupNext = static_cast<Pass*>(a_places[i + 1].pass);
		a_first = static_cast<Pass*>(a_places.front().pass);
		a_last = static_cast<Pass*>(a_places.back().pass);
		a_last->passGroupNext = nullptr;
	}

	// A frame begins (State::Reset)
	void Tick();
	// The two hand-outs of passes and the place before the sky. After every other hook on them, so ours looks at what they decided.
	void Install();
	// For any other feature that draws something in the lit scene only (test and write) before the sky: call it in that frame, and the
	// copies of the scene's depth get what it added. The thread that renders.
	void AddedDepth();
	// Is this shape out of a far block (.bto)
	bool OfFarBlock(const RE::BSGeometry* a_geometry);

	// Terrain Blending keeps the scene's depth in two pictures of its own, made after the depth pass. What the lit scene added goes in the
	// way Terrain Blending would have put it there: the nearer of the two (its DepthBlend.hlsl).
	inline constexpr const char kFillDepth[] = R"(
RWTexture2D<float> Blended : register(u0);
RWTexture2D<unorm float> Blended16 : register(u1);
Texture2D<unorm float> Main : register(t0);
[numthreads(8, 8, 1)] void main(uint3 at : SV_DispatchThreadID)
{
	const float now = Main[at.xy];
	if (now < Blended[at.xy]) {
		Blended[at.xy] = now;
		Blended16[at.xy] = now;
	}
})";
}
