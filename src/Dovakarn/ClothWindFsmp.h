#pragma once

// Dovakarn fork of Community Shaders (GPL-3.0 with the Modding and Linking exceptions): hands the gusts of Features/Wind to cloth.
// Written by the Dovakarn team, 2026-12-23.
//
// Faster HDT-SMP (hdtSMP64.dll, https://github.com/DaymareOn/hdtSMP64, GPL-3.0) tells any plugin that asks when it is about to move
// cloth, and lets it push. ClothWind.h says how hard. Without hdtSMP64, with a version this was not written for, or with the wind
// off, nothing happens and nothing is said on screen.

#include "ClothWind.h"

#include <span>

namespace DovakarnClothWind
{
	/** @brief At kPostLoad, once: asks hdtSMP64 for its interface, which comes a moment later. */
	void Listen();

	/** @brief Main thread, once a frame: the gusts in the air as the shader gets them, and the people near the camera whose cloth they
	 *  push and keep off their legs (the first kMostWearers). A strength of 0 does neither. */
	void Publish(const DovakarnWind::GpuWind& a_wind, float a_strength, std::span<const DovakarnWind::Wearer> a_wearers, bool a_log);

	/** @brief Main thread, just before a frame is drawn: whoever was put somewhere else since the last one is drawn whole there, with
	 *  their cloth (ClothCarry.h, StandUp). */
	void BeforeDrawing();

	/** @brief The wind was turned off. */
	void Clear();
}
