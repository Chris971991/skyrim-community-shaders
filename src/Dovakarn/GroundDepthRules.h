#pragma once

// Dovakarn fork of Community Shaders 1.8.3 (GPL-3.0): what the ground's relief goes by (GroundDepth.h), without a line of the game's,
// so that tools/dovakarn-tests/ground-depth.cpp can try it.

#include <algorithm>
#include <cctype>
#include <cstdint>
#include <string>
#include <string_view>

namespace DovakarnGroundDepth
{
	struct Switches
	{
		bool enabled = false;
		int depth = 80;    // hundredths
		int reach = 3072;  // units, the switch Far
		int steps = 8;
		std::string flat;  // names, a comma between two

		bool operator==(const Switches&) const = default;
	};

	// The bits of ExtraFeatureDescriptor that Ground/Ground.hlsli reads. 0 to 5: this layer has heights; 9: one of them has;
	// 16 to 23: depth; 24 to 28: how far, in 256 units; 29 to 31: the most steps, in fours. 6 to 8 are Extended Translucency's.
	inline constexpr uint32_t kAnyLayer = 1u << 9;
	inline constexpr uint32_t kMine = 0x3Fu | kAnyLayer | 0xFFFF0000u;

	inline uint32_t Pack(const Switches& a_on, uint32_t a_layers)
	{
		a_layers &= 0x3F;
		if (!a_layers || a_on.depth <= 0 || a_on.reach < 256)
			return 0;
		return a_layers | kAnyLayer | static_cast<uint32_t>(std::clamp(a_on.depth, 0, 255)) << 16 | static_cast<uint32_t>(std::clamp(a_on.reach / 256, 1, 31)) << 24 |
		       static_cast<uint32_t>(std::clamp((a_on.steps + 3) / 4 - 1, 0, 7)) << 29;
	}

	inline std::string Lower(std::string_view a_text)
	{
		std::string out(a_text);
		for (char& c : out)
			c = c == '/' ? '\\' : static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
		return out;
	}

	/** @brief "textures\landscape\dirt02_p.dds" for a picture named "Data\Textures\Landscape\Dirt02.dds" or any part of that; empty: not a picture. */
	inline std::string HeightName(std::string_view a_picture)
	{
		std::string name = Lower(a_picture);
		if (const auto at = name.find("textures\\"); at != std::string::npos)
			name.erase(0, at);
		else
			name.insert(0, "textures\\");
		if (name.size() < 14 || !name.ends_with(".dds"))
			return {};
		name.insert(name.size() - 4, "_p");
		return name;
	}

	/** @brief Is this picture among those that stay flat? An entry is its file name, or the end of its path, without .dds. */
	inline bool StaysFlat(std::string_view a_heightName, std::string_view a_flat)
	{
		const std::string name = a_heightName.size() > 6 ? Lower(a_heightName.substr(0, a_heightName.size() - 6)) : std::string();
		std::string all = Lower(a_flat);
		for (std::size_t from = 0; from < all.size();) {
			const std::size_t to = std::min(all.find(',', from), all.size());
			std::string_view one(all.data() + from, to - from);
			while (!one.empty() && one.front() == ' ')
				one.remove_prefix(1);
			while (!one.empty() && one.back() == ' ')
				one.remove_suffix(1);
			if (!one.empty() && name.ends_with(one) && (name.size() == one.size() || name[name.size() - one.size() - 1] == '\\'))
				return true;
			from = to + 1;
		}
		return false;
	}
}
