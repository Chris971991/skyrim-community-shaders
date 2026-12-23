#pragma once

// Dovakarn (GPL-3.0, 2026-12-23): what happens when Windows resets the graphics card under the game.
//
// Skyrim never looks whether its card is still there. After a reset every call to it fails, and the first place that waits for
// the card (BSGraphics::Renderer::MapDynamicTriShapeDynamicData, id 77271: GetData, Sleep(1), again) waits for ever: a frozen
// picture, no crash log, no word why. This watch ends such a game at once and says so:
//  - it is told by Windows itself (ID3D11Device4::RegisterDeviceRemovedEvent), by what Present answers, and by that endless wait;
//  - it writes the reason, the part of the frame the card did not finish, and what was being drawn into CommunityShaders.log, and
//    a report for the launcher (freeze-<date>.log beside it, FREEZE_CARD; skyrp docs/systems/crash-reports.md);
//  - it shows one Windows message and ends the process. Nothing of it runs while the card answers.
//
// The part of the frame: Mark() leaves a marker in the card's work at the end of each part. A card that stands still in the
// middle of a frame has done the markers before the place and not the ones after it. They have to be read before Windows resets
// the card (2 seconds), because nothing can be read from it afterwards: the engine's endless wait does that after half a second.
//
// No game code here: tools/dovakarn-tests/card-watch.cpp runs this file against a real Direct3D device that is really removed.

#include <d3d11.h>

#include <cstdint>
#include <string>

extern "C"
{
	// A test tool writes it (WriteProcessMemory), never a player: 1 the next Present says the card is gone, 2 the engine's wait
	// says so, 3 Windows says so. The card itself is fine all the while
	__declspec(dllexport) extern volatile int DovakarnCardPlant;
}

namespace DovakarnCard
{
	enum class Part : uint8_t
	{
		Shadows,         // everything up to the end of the shadow maps
		EarlyFeatures,   // the features that run right after them
		Depth,           // the depth pass, and what else comes before the lit scene
		BeforeLit,       // the features before the lit scene (contact shadows and so on)
		Lit,             // the lit scene
		BouncedLight,    // Screen Space GI
		Composite,       // the rest of the deferred passes
		WaterSky,        // water, sky, effects
		Upscaler,        // DLSS or FSR with what they need
		PostEffects,     // the picture's last passes
		Interface,       // HUD, menus, overlay, up to Present
		Count
	};
	const char* Name(Part a_part);

	struct Host
	{
		void (*log)(const char* a_line, bool a_bad) = nullptr;  // one line, on the disk when it returns
		std::string (*scene)() = nullptr;                       // what was being drawn, in a few words (upscaler, size, place)
		void (*alive)() = nullptr;                              // twice a second while the message is up
		void (*end)() = nullptr;                                // ends the game; the default is TerminateProcess
		void (*message)(const wchar_t* a_text) = nullptr;       // shows it and comes back when it was read; the default is a message box
		std::wstring reportFolder;                              // where CommunityShaders.log is
		std::wstring gameFolder;                                // whose game this was, as a number in the report
		bool showMessage = true;
		bool marks = true;
	};

	void Start(ID3D11Device* a_device, ID3D11DeviceContext* a_context, Host a_host);

	// The render thread's: the card has everything of this part now
	void Mark(Part a_part);
	// Present's answer. Comes back only when the card is still there
	void Presented(HRESULT a_answer);
	// Instead of the Sleep(1) in the engine's wait. Comes back only when the card is still there
	void EngineWaits(DWORD a_ms);

	// The card's memory: used and allowed, in MB, in words
	std::string Memory();
}
