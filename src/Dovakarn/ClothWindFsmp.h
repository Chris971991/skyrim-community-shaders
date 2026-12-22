#pragma once

// Dovakarn fork of Community Shaders (GPL-3.0 with the Modding and Linking exceptions): hands the gusts of Features/Wind to cloth.
// Written by the Dovakarn team, 2026-12-23.
//
// Faster HDT-SMP (hdtSMP64.dll, https://github.com/DaymareOn/hdtSMP64, GPL-3.0) tells any plugin that asks when it is about to move
// cloth, and lets it push. ClothWind.h says how hard. Without hdtSMP64, with a version this was not written for, or with the wind
// off, nothing happens and nothing is said on screen.

#include "WindSources.h"

namespace DovakarnClothWind
{
	/** @brief At kPostLoad, once: asks hdtSMP64 for its interface, which comes a moment later. */
	void Listen();

	/** @brief Main thread, once a frame: the gusts in the air as the shader gets them. A strength of 0, or none in the air, pushes nothing. */
	void Publish(const DovakarnWind::GpuWind& a_wind, float a_strength, bool a_log);

	/** @brief The wind was turned off. */
	void Clear();
}
