#pragma once

// Dovakarn (GPL-3.0, 2026-12-23): the game's side of the card watch (CardWatch.h says what it is for).
//
//   Data\SKSE\Plugins\CommunityShaders_Dovakarn.ini
//   [Card]
//   Message=1   ; 0: no Windows message when Windows reset the graphics card, the game just ends (for tests with nobody there)
//   Marks=1     ; 0: no markers in the frame, so the log cannot say which part the card stood in
//
// The game ends in both cases: Skyrim cannot draw again after a reset, it only stands still for ever.

namespace DovakarnCard
{
	// Once, when the game has its Direct3D device
	void WatchGame();
	// Once a frame, on the thread that draws: where the player is and what draws the picture, for the report
	void NoteScene();
}
