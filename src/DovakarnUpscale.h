#pragma once

// Dovakarn fork of Community Shaders 1.8.3 (GPL-3.0): dynamic resolution for the FSR upscaler, and a test switch.
// Modified by the Dovakarn team, 2026-12-19. Every change in this fork is listed in DOVAKARN_CHANGES.txt.
//
//   Data\SKSE\Plugins\CommunityShaders_Dovakarn.ini
//   [Upscale]
//   DynamicResolution=0   ; 1: with FSR on, the render scale follows the graphics card: lower while the card holds the
//                         ;    frame rate under its target, higher again while the card has time to spare
//   TargetFps=0           ; the frame rate to hold; 0: Display Tweaks' FramerateLimit, else the screen's refresh rate
//   MinScale=0.5          ; the smallest render scale (render size / screen size per side)
//   MaxScale=1.0          ; the largest
//   Log=0                 ; 1: log the scale, the frame time and how often the card was behind every 10 seconds
//   Settle=1              ; 1: DLSS never works in the main menu, in a loading screen or while the game still settles after
//                         ;    one: the frame is drawn at full size with TAA until then (Dovakarn/Settle.h says why); 2: FSR
//                         ;    neither; 0: both always, and their history never starts anew, as before 23/12/2026
//   SettleSeconds=5       ; the shortest wait after an arrival, in seconds
//   Preset=0              ; which of NVIDIA's models DLSS draws with: J, K, L or M; 0: the player's own setting (presetDLSS), and
//                         ;    with that at its default M for Quality and Balanced on an RTX 40 or 50, J for full size and the older cards
//   Mask=1                ; 0: the upscaler is not told where the game's own smoothing takes less of the last picture (its TAA mask)
//   Widen=1               ; 0: DLSS gets the game's motion as it is; 1: what is far takes the motion of a nearer dot within 2 dots
//   Mip=1                 ; how much finer than for its own small size DLSS has pictures on things read (0 to 1; NVIDIA: 1)
//   FsrMip=0.5            ; the same for FSR (AMD's own rule says 1; on our ground 0.5 is as near the true picture or nearer, with less shimmer)
//   FsrHdr=1              ; 1: FSR is told that the picture goes above white, as ours does (a bright sky, a fire); 0: it takes it for one that does not
//   FsrLens=1             ; 1: FSR gets the main camera's own near, far and view; 0: the engine's globals, whichever camera set them last
//   Flies=1               ; FSR is told where embers, sparks, flames and magic fly, and how much of it (0 to 1; Dovakarn/Flies.h); 0: it is not
//   Fsr4=0                ; 1: on a Radeon that has FSR 4, AMD's own signed DLL draws in place of the FSR 3.1 that is built in, through DirectX 12
//                         ; (Dovakarn/FsrDx12.h); every other card keeps the built-in one. 2: on any card, whatever AMD's DLL has for it (for tests).
//                         ; Needs AMD's two files in Data/Shaders/Upscaling/FSR4
//   FliesRain=1           ; with that: how many times its own cover rain and snow count (1 to 4: more shows more of the rain, and rougher edges behind it)
// A missing file or key means the default shown. All from Settle down are the server's to set for
// everybody too (CommunityShaders_DovakarnServer.ini); the player's own file wins. With LiveReload=1 ([Perf]) all are read again when
// the player's file changes, so one game run can compare them.
//
// How "the card holds the frame back" is told (no profiler, no flush): an event query is ended once a frame when the
// scene's GPU work is all submitted (the start of the UI pass); at the same point one frame later it is polled without a
// flush. Still pending means the card had not finished the previous frame while the processor had already built the
// next one: the card is the bottleneck. When the processor is the bottleneck (most Dovakarn PCs) the card is idle by
// then, the controller raises the scale to MaxScale, and upscaling never softens a picture it cannot speed up.
//
// Exported for in-run A/B measuring (written by a test tool with WriteProcessMemory; never by players):
//   DovakarnUpscaleOverride  -1 the settings; 0 no upscaling (TAA); 1..4 FSR fixed at that quality mode
//                            (1 Quality, 2 Balanced, 3 Performance, 4 Ultra Performance); 5 DLSS Quality, 6 DLSS
//                            Balanced, 7 DLSS at full size (DLAA), 8 FSR at full size; 10 dynamic (needs the INI's
//                            DynamicResolution=1, which sizes FSR for it at start)
//   DovakarnUpscaleScale     the render scale in use, DovakarnUpscaleBehind the share of recent frames the card was
//                            behind (0..1), DovakarnUpscaleFrameMs the smoothed frame time (read only)
//   DovakarnUpscalePictures  how many pictures were handed to DLSS or FSR since the start, DovakarnUpscaleForgotten how many of
//                            them with the word to forget all before them (Dovakarn/HistoryCut.h). In play the second stands still

#include <d3d11.h>

extern "C"
{
	__declspec(dllexport) extern volatile int DovakarnUpscaleOverride;
	__declspec(dllexport) extern volatile float DovakarnUpscaleScale;
	__declspec(dllexport) extern volatile float DovakarnUpscaleBehind;
	__declspec(dllexport) extern volatile float DovakarnUpscaleFrameMs;
	__declspec(dllexport) extern volatile unsigned DovakarnUpscalePictures;
	__declspec(dllexport) extern volatile unsigned DovakarnUpscaleForgotten;
}

namespace DovakarnHistory
{
	class Cut;
}

namespace DovakarnUpscale
{
	struct Settings
	{
		bool dynamicResolution = false;
		float targetFps = 0.0f;
		float minScale = 0.5f;
		float maxScale = 1.0f;
		bool log = false;
		int settle = 1;
		float settleSeconds = 5.0f;
		unsigned preset = 0;  // 0 the player's own setting, else 1 J, 2 K, 3 L, 4 M
		bool mask = true;
		bool widen = true;
		float mip = 1.0f;
		float fsrMip = 0.5f;
		bool fsrHdr = true;
		bool fsrLens = true;
		float flies = 1.0f;
		float fliesRain = 1.0f;
		int fsr4 = 0;
	};

	inline Settings settings{};

	void Load();

	// Once a frame before anything of it is drawn; a_menu: the main menu or a loading screen is open. True: no menu, but the frame
	// before took as long as a load
	bool BeginFrame(bool a_menu);
	bool Waiting();
	// Whether the upscaler the settings name must leave this frame to TAA
	bool HeldBack(bool a_dlss, bool a_fsr);
	// Once for every picture DLSS or FSR was handed, with what it was really told: counts, and says in the log when an upscaler
	// has to forget again and again
	void Told(bool a_forget, const DovakarnHistory::Cut& a_history);

	// FSR must be sized for the whole screen at start when the scale may change at run time
	bool SizeForDynamic();

	// The quality mode the override forces (1..4), 0 for no upscaling, or -1 when the override is not set to a fixed mode
	int OverrideFixedMode();

	// Whether the controller's scale is in use this frame (dynamic on, FSR the method, no fixed override)
	bool DynamicInUse(bool a_fsrActive);

	// The controller's current render scale
	float DynamicScale();

	// Once a frame, when the scene's GPU work is all submitted (the start of the UI pass)
	void OnSceneSubmitted(ID3D11Device* a_device, ID3D11DeviceContext* a_context, double a_refreshRate, bool a_fsrActive);
}
