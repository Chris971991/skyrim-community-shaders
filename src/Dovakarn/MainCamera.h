#pragma once

// Dovakarn (GPL-3.0, 2026-12-23): the camera the world is drawn with, this frame's and last frame's, for whoever has to know it after
// the world is drawn (DLSS, FSR, the light round the sun).
//
// globals::game::frameBufferCached is not it: that is the last per-frame buffer the game filled, for whichever camera: the shadows', the
// first person's (which stands at 0, 0, 120), the 3D items' of a menu. The engine keeps what it knows of each camera in a list
// (BSGraphics::State::cameraDataCacheA). Main::RenderPlayerView (id 36559) works out the main camera's entry once a frame, before it
// draws anything of the world (0x140e57260, then 0x140e57170 moves the numbers of the frame before), and nothing else does. So the entry
// stands still until the menus are drawn, and its two frames are the very ones the motion vectors are made of. (A menu with a 3D item
// moves every camera's numbers once more after that, which leaves the main one's last frame what it was.)
// Read from a running game's memory: tools/dovakarn-tests/history.cpp has such an entry in it.
//
// CommonLib's own reader of this list (State::FindCameraDataCache) looks 8 bytes beside the jitter flag, so the layout is written out here.

#include <cmath>
#include <cstddef>
#include <cstdint>

namespace DovakarnCamera
{
	// The engine's entry (SkyrimSE.exe 1.6.1170, made by 0x140e58b80). Row vectors: a place times the matrix, and places are measured from the
	// camera itself, so the view only turns. "Still": without the upscaler's tiny shift
	struct Entry
	{
		const void* camera;         // 000 NiCamera*
		uint64_t pad;               // 008
		float up[4];                // 010
		float right[4];             // 020
		float ahead[4];             // 030
		float view[4][4];           // 040
		float lens[4][4];           // 080
		float all[4][4];            // 0C0 view and lens
		float allNow[4][4];         // 100 the next, kept for the frame after
		float allStill[4][4];       // 140
		float allStillBefore[4][4]; // 180 last frame's
		float lensStill[4][4];      // 1C0
		uint8_t rest[0x60];         // 200
		float at[3];                // 260
		float atNow[3];             // 26C the same, kept for the frame after
		float atBefore[3];          // 278 last frame's
		bool shifted;               // 284 every camera is in the list twice: with the upscaler's shift and without
		uint8_t tail[0xB];          // 285
	};
	static_assert(offsetof(Entry, view) == 0x40 && offsetof(Entry, allStillBefore) == 0x180 && offsetof(Entry, lensStill) == 0x1C0);
	static_assert(offsetof(Entry, at) == 0x260 && offsetof(Entry, atBefore) == 0x278 && offsetof(Entry, shifted) == 0x284 && sizeof(Entry) == 0x290);

	inline const Entry* Find(const Entry* a_list, uint32_t a_count, const void* a_camera)
	{
		const Entry* other = nullptr;
		for (uint32_t i = 0; a_camera && i < a_count; ++i)
			if (a_list[i].camera == a_camera) {
				if (a_list[i].shifted)
					return &a_list[i];
				other = &a_list[i];
			}
		return other;
	}

	struct Camera
	{
		bool known = false;
		float at[3]{}, before[3]{};
		float right[3]{ 1, 0, 0 }, up[3]{ 0, 0, 1 }, ahead[3]{ 0, 1, 0 };
		float lens[4][4]{ { 1, 0, 0, 0 }, { 0, 1, 0, 0 }, { 0, 0, 1, 0 }, { 0, 0, 0, 1 } };          // the view to the picture
		float back[4][4]{ { 1, 0, 0, 0 }, { 0, 1, 0, 0 }, { 0, 0, 1, 0 }, { 0, 0, 0, 1 } };          // the picture to the view
		float toBefore[4][4]{ { 1, 0, 0, 0 }, { 0, 1, 0, 0 }, { 0, 0, 1, 0 }, { 0, 0, 0, 1 } };      // this picture to the one before
		float fromBefore[4][4]{ { 1, 0, 0, 0 }, { 0, 1, 0, 0 }, { 0, 0, 1, 0 }, { 0, 0, 0, 1 } };
	};

	namespace detail
	{
		using Matrix = double[4][4];

		inline bool Invert(const Matrix& a_in, Matrix& a_out)
		{
			double rows[4][8]{};
			for (int i = 0; i < 4; ++i) {
				for (int j = 0; j < 4; ++j)
					rows[i][j] = a_in[i][j];
				rows[i][4 + i] = 1;
			}
			for (int c = 0; c < 4; ++c) {
				int best = c;
				for (int i = c + 1; i < 4; ++i)
					if (std::abs(rows[i][c]) > std::abs(rows[best][c]))
						best = i;
				if (!(std::abs(rows[best][c]) > 1e-30))
					return false;
				for (int j = 0; j < 8; ++j) {
					const double v = rows[c][j];
					rows[c][j] = rows[best][j], rows[best][j] = v;
				}
				for (int j = 7; j >= c; --j)
					rows[c][j] /= rows[c][c];
				for (int i = 0; i < 4; ++i)
					if (i != c)
						for (int j = 7; j >= c; --j)
							rows[i][j] -= rows[i][c] * rows[c][j];
			}
			for (int i = 0; i < 4; ++i)
				for (int j = 0; j < 4; ++j)
					a_out[i][j] = rows[i][4 + j];
			return true;
		}

		inline void Times(const Matrix& a_left, const Matrix& a_right, Matrix& a_out)
		{
			for (int i = 0; i < 4; ++i)
				for (int j = 0; j < 4; ++j)
					a_out[i][j] = a_left[i][0] * a_right[0][j] + a_left[i][1] * a_right[1][j] + a_left[i][2] * a_right[2][j] + a_left[i][3] * a_right[3][j];
		}

		inline bool Put(const Matrix& a_from, float (&a_to)[4][4])
		{
			for (int i = 0; i < 4; ++i)
				for (int j = 0; j < 4; ++j)
					if (!std::isfinite(a_to[i][j] = float(a_from[i][j])))
						return false;
			return true;
		}
	}

	// False (and nothing changed): the entry holds no camera yet
	inline bool Read(const Entry& a_entry, Camera& a_camera)
	{
		Camera now;
		detail::Matrix lens, back, turn{}, before, half, whole, inverse;
		for (int i = 0; i < 4; ++i)
			for (int j = 0; j < 4; ++j) {
				lens[i][j] = now.lens[i][j] = a_entry.lensStill[i][j];
				before[i][j] = a_entry.allStillBefore[i][j];
			}
		for (int i = 0; i < 3; ++i) {
			now.at[i] = a_entry.at[i], now.before[i] = a_entry.atBefore[i];
			now.right[i] = a_entry.view[i][0], now.up[i] = a_entry.view[i][1], now.ahead[i] = a_entry.view[i][2];
			turn[0][i] = now.right[i], turn[1][i] = now.up[i], turn[2][i] = now.ahead[i];
			turn[3][i] = double(now.at[i]) - now.before[i];  // a place seen from this frame's camera, as seen from last frame's
			if (!std::isfinite(now.at[i]) || !std::isfinite(now.right[i]) || !std::isfinite(now.up[i]) || !std::isfinite(now.ahead[i]))
				return false;
		}
		turn[3][3] = 1;
		if (!detail::Invert(lens, back) || !detail::Put(back, now.back))
			return false;
		detail::Times(back, turn, half);
		detail::Times(half, before, whole);
		// The very first frame of a camera has none before it: the picture then is its own one before, and nobody has a memory to use it on
		if (!detail::Invert(whole, inverse) || !detail::Put(whole, now.toBefore) || !detail::Put(inverse, now.fromBefore)) {
			const Camera still;
			for (int i = 0; i < 4; ++i)
				for (int j = 0; j < 4; ++j)
					now.toBefore[i][j] = still.toBefore[i][j], now.fromBefore[i][j] = still.fromBefore[i][j];
		}
		now.known = true;
		a_camera = now;
		return true;
	}

	// Called in one place, once a frame: when the world is drawn and before anything is done to the picture (Upscaling::Main_PostProcessing)
	void Take();

	// What Take() found. Only good after the world is drawn. known is false until there was a world, and when the engine had no entry
	const Camera& Now();
}
