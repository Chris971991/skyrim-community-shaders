#pragma once

#include "EngineFix.h"

/**
 * @brief Answers BSShaderPropertyLightData::AddLight's common "already listed" case with an AVX2 search.
 *
 * Ported by the Dovakarn team (2026-12-19) from upstream Community Shaders 7626656c (#3031), GPL-3.0.
 * Misses, and calls made while the engine rebuilds the list, still run the engine routine.
 * Switch: [Perf] LightListSearchFix in CommunityShaders_Dovakarn.ini (read on every call, so LiveReload can flip it).
 */
struct LightListSearchFix : EngineFix
{
	std::string GetName() override { return "Light List Search Fix"; }

	void Install() override;
};
