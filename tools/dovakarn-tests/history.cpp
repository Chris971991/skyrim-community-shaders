// Dovakarn (GPL-3.0, 2026-12-23): tries when DLSS and FSR are told to forget the pictures before, and which camera is asked, without the
// game. Built and run by itself, or with planted faults by history.py beside it:
//   cl /nologo /std:c++20 /DNOMINMAX /EHsc /W4 /WX /I src tools\dovakarn-tests\history.cpp /Fe:history.exe
// Exit code 0: all held.

#include "Dovakarn/HistoryCut.h"
#include "Dovakarn/MainCamera.h"
#include "Dovakarn/Settle.h"

#include <cmath>
#include <cstdio>
#include <cstring>
#include <vector>

namespace
{
	int failed = 0, checked = 0;
	void Check(bool a_held, const char* a_what)
	{
		++checked;
		if (!a_held) {
			++failed;
			std::printf("FAILED: %s\n", a_what);
		}
	}
	bool Near(double a_value, double a_wanted, double a_within) { return std::abs(a_value - a_wanted) <= a_within; }

	using DovakarnCamera::Camera;
	using DovakarnCamera::Entry;

	// Three entries of the engine's list as they stood in a running game (first person, walking, 2026-12-23 00:08): the first person's camera,
	// the main one with the upscaler's shift, the main one without. Only the cameras' addresses are changed, to 1 and 2
	constexpr uint32_t kGame[3][sizeof(Entry) / 4] = {
		{ 0x1u, 0, 0, 0, 0, 0x3E67239Cu, 0x3F7964A2u, 0, 0x3F800000u, 0, 0, 0, 0, 0x3F7964A2u, 0xBE67239Cu, 0, 0x3F800000u, 0, 0, 0, 0, 0x3E67239Cu, 0x3F7964A2u, 0, 0, 0x3F7964A2u,
			0xBE67239Cu, 0, 0, 0, 0, 0x3F800000u, 0x3F122F49u, 0, 0, 0, 0, 0x3FAE9C09u, 0, 0, 0x389868C8u, 0x39CA4589u, 0x3F801002u, 0x3F800000u, 0, 0, 0xC0A01403u, 0, 0x3F122F49u, 0, 0, 0,
			0x389479D4u, 0x3E9DD859u, 0x3F7983D2u, 0x3F7964A2u, 0xB7899BC0u, 0x3FAA178Du, 0xBE674084u, 0xBE67239Cu, 0, 0, 0xC0A01403u, 0, 0x3F122F49u, 0, 0, 0, 0, 0x3E9DA716u, 0x3F7983D2u, 0x3F7964A2u,
			0, 0x3FAA1A68u, 0xBE674084u, 0xBE67239Cu, 0, 0, 0xC0A01403u, 0, 0x3F122F49u, 0, 0, 0, 0, 0x3E9DA716u, 0x3F7983D2u, 0x3F7964A2u, 0, 0x3FAA1A68u, 0xBE674084u, 0xBE67239Cu, 0, 0, 0xC0A01403u,
			0, 0x3F122F49u, 0, 0, 0, 0, 0x3E9DA716u, 0x3F7983D2u, 0x3F7964A2u, 0, 0x3FAA1A68u, 0xBE674084u, 0xBE67239Cu, 0, 0, 0xC0A01403u, 0, 0x3F122F49u, 0, 0, 0, 0, 0x3FAE9C09u, 0, 0, 0x80000000u,
			0x80000000u, 0x3F801002u, 0x3F800000u, 0, 0, 0xC0A01403u, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0x42F83AE1u, 0, 0, 0x42F83AE1u, 0, 0, 0x42F83AE1u,
			0x1u, 0, 0 },
		{ 0x2u, 0, 0, 0, 0x3EFB64F8u, 0x3EEA5992u, 0x3F3DC0CCu, 0, 0x3F2E8F5Eu, 0xBF3B4187u, 0xB2800000u, 0, 0x3F0ACC67u, 0x3F016350u, 0xBF2BD79Du, 0, 0x3F2E8F5Eu, 0x3EFB64F8u,
			0x3F0ACC67u, 0, 0xBF3B4187u, 0x3EEA5992u, 0x3F016350u, 0, 0xB2800000u, 0x3F3DC0CCu, 0xBF2BD79Du, 0, 0, 0, 0, 0x3F800000u, 0x3F122F49u, 0, 0, 0, 0, 0x3FAE9C09u, 0, 0, 0xB89868C8u,
			0xB9CA4587u, 0x3F803012u, 0x3F800000u, 0, 0, 0xC1705A21u, 0, 0x3EC756D9u, 0x3F2B6A26u, 0x3F0B0087u, 0x3F0ACC67u, 0xBED5E0BBu, 0x3F1FCAF1u, 0x3F0193E7u, 0x3F016350u, 0x384C9393u,
			0x3F81752Fu, 0xBF2C1826u, 0xBF2BD79Du, 0, 0, 0xC1705A21u, 0, 0x3EC75C03u, 0x3F2B77DBu, 0x3F0B0087u, 0x3F0ACC67u, 0xBED5DBEBu, 0x3F1FD7B8u, 0x3F0193E7u, 0x3F016350u, 0xB2122F49u,
			0x3F816CB3u, 0xBF2C1826u, 0xBF2BD79Du, 0, 0, 0xC1705A21u, 0, 0x3EC75C03u, 0x3F2B77DBu, 0x3F0B0087u, 0x3F0ACC67u, 0xBED5DBEBu, 0x3F1FD7B8u, 0x3F0193E7u, 0x3F016350u, 0xB2122F49u,
			0x3F816CB3u, 0xBF2C1826u, 0xBF2BD79Du, 0, 0, 0xC1705A21u, 0, 0x3ECF2C28u, 0x3F25682Fu, 0x3F0616A8u, 0x3F05E460u, 0xBECE4CA5u, 0x3F261B64u, 0x3F06A7F0u, 0x3F067571u, 0, 0x3F816CB3u,
			0xBF2C1824u, 0xBF2BD79Bu, 0, 0, 0xC1705A21u, 0, 0x3F122F49u, 0, 0, 0, 0, 0x3FAE9C09u, 0, 0, 0x80000000u, 0x80000000u, 0x3F803012u, 0x3F800000u, 0, 0, 0xC1705A21u, 0, 0, 0, 0, 0, 0, 0, 0, 0,
			0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0xC439AF4Au, 0x44A16619u, 0x42FD8472u, 0xC439AF4Au, 0x44A16619u, 0x42FD8472u, 0xC439AF59u, 0x44A16786u, 0x42FD8634u, 0x1u, 0, 0 },
		{ 0x2u, 0, 0, 0, 0x3EFB64F8u, 0x3EEA5992u, 0x3F3DC0CCu, 0, 0x3F2E8F5Eu, 0xBF3B4187u, 0xB2800000u, 0, 0x3F0ACC67u, 0x3F016350u, 0xBF2BD79Du, 0, 0x3F2E8F5Eu, 0x3EFB64F8u,
			0x3F0ACC67u, 0, 0xBF3B4187u, 0x3EEA5992u, 0x3F016350u, 0, 0xB2800000u, 0x3F3DC0CCu, 0xBF2BD79Du, 0, 0, 0, 0, 0x3F800000u, 0x3F122F49u, 0, 0, 0, 0, 0x3FAE9C09u, 0, 0, 0x80000000u,
			0x80000000u, 0x3F803012u, 0x3F800000u, 0, 0, 0xC1705A21u, 0, 0x3EC75C03u, 0x3F2B77DBu, 0x3F0B0087u, 0x3F0ACC67u, 0xBED5DBEBu, 0x3F1FD7B8u, 0x3F0193E7u, 0x3F016350u, 0xB2122F49u,
			0x3F816CB3u, 0xBF2C1826u, 0xBF2BD79Du, 0, 0, 0xC1705A21u, 0, 0x3EC75C03u, 0x3F2B77DBu, 0x3F0B0087u, 0x3F0ACC67u, 0xBED5DBEBu, 0x3F1FD7B8u, 0x3F0193E7u, 0x3F016350u, 0xB2122F49u,
			0x3F816CB3u, 0xBF2C1826u, 0xBF2BD79Du, 0, 0, 0xC1705A21u, 0, 0x3EC75C03u, 0x3F2B77DBu, 0x3F0B0087u, 0x3F0ACC67u, 0xBED5DBEBu, 0x3F1FD7B8u, 0x3F0193E7u, 0x3F016350u, 0xB2122F49u,
			0x3F816CB3u, 0xBF2C1826u, 0xBF2BD79Du, 0, 0, 0xC1705A21u, 0, 0x3ECF2C28u, 0x3F25682Fu, 0x3F0616A8u, 0x3F05E460u, 0xBECE4CA5u, 0x3F261B64u, 0x3F06A7F0u, 0x3F067571u, 0, 0x3F816CB3u,
			0xBF2C1824u, 0xBF2BD79Bu, 0, 0, 0xC1705A21u, 0, 0x3F122F49u, 0, 0, 0, 0, 0x3FAE9C09u, 0, 0, 0x80000000u, 0x80000000u, 0x3F803012u, 0x3F800000u, 0, 0, 0xC1705A21u, 0, 0, 0, 0, 0, 0, 0, 0, 0,
			0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0xC439AF4Au, 0x44A16619u, 0x42FD8472u, 0xC439AF4Au, 0x44A16619u, 0x42FD8472u, 0xC439AF59u, 0x44A16786u, 0x42FD8634u, 0, 0, 0 },
	};

	constexpr float kMain[3] = { 165495, -90427, 10935 };  // where Chris stood on 2026-12-23, and what the last buffer held in turn
	constexpr float kFlat[3] = { 0, 0, 1 }, kShadow[3] = { 167890, -98920, 23065 };

	// The rule as it was in 719b3579a, asked with the last buffer
	struct Old
	{
		float last[3]{};
		bool Picture(const float (&a_at)[3])
		{
			float far2 = 0;
			for (int i = 0; i < 3; ++i)
				far2 += (a_at[i] - last[i]) * (a_at[i] - last[i]), last[i] = a_at[i];
			return far2 > 1000.0f * 1000.0f;
		}
	};

	// A game: its cameras, its clock, and an upscaler that is told what the plugin would tell it
	struct Game
	{
		std::vector<Entry> list;
		float at[3]{ kMain[0], kMain[1], kMain[2] }, buffer[3]{};
		double now = 1000.0;
		bool waits = true;  // DLSS waits for the game to settle ([Upscale] Settle=1); FSR does not
		uint32_t frames = 0, told = 0;
		DovakarnSettle::Settle settle;
		DovakarnHistory::Cut cut;
		DovakarnHistory::Count count;
		Camera camera;
		Old old;
		uint32_t oldTold = 0, warned = 0;

		static Entry Make(const void* a_camera, bool a_shifted, const float (&a_at)[3], const float (&a_before)[3])
		{
			Entry e;
			std::memcpy(&e, kGame[a_shifted ? 1 : 2], sizeof(e));
			e.camera = a_camera, e.shifted = a_shifted;
			for (int i = 0; i < 3; ++i)
				e.at[i] = e.atNow[i] = a_at[i], e.atBefore[i] = a_before[i];
			return e;
		}

		// One frame; true: the upscaler drew it and was told to forget
		bool Frame(double a_ms = 16, bool a_menu = false)
		{
			const auto* main = reinterpret_cast<const void*>(uintptr_t(2));
			const float before[3] = { camera.at[0], camera.at[1], camera.at[2] };
			now += a_ms / 1000.0;
			++frames;
			settle.Frame(now, a_menu, 5.0);
			cut.Frame(a_menu, settle.Anew() && !a_menu);

			// The engine: shadows, the first person's, the main one, in a list that is not in any order to count on
			list.clear();
			list.push_back(Make(reinterpret_cast<const void*>(uintptr_t(5)), true, kShadow, kShadow));
			list.push_back(Make(reinterpret_cast<const void*>(uintptr_t(1)), true, kFlat, kFlat));
			list.push_back(Make(main, false, at, before));
			list.push_back(Make(main, true, at, before));
			// ... and the buffer it filled last: another camera's on most frames
			const float(&last)[3] = frames % 5 == 1 ? kShadow : frames % 5 == 3 ? kFlat : at;
			for (int i = 0; i < 3; ++i)
				buffer[i] = last[i];

			const auto* entry = DovakarnCamera::Find(list.data(), uint32_t(list.size()), main);
			if (!entry || !DovakarnCamera::Read(*entry, camera))
				camera.known = false;
			if (waits && settle.Waiting()) {
				cut.Missed();
				return false;
			}
			oldTold += old.Picture(buffer);
			const bool forget = cut.Picture(camera.known, camera.at);
			told += forget;
			warned += count.Told(forget, cut.Expected());
			return forget;
		}
		// So many seconds of moving at this speed, in units a second: how often the upscaler was told to forget
		uint32_t Move(double a_seconds, double a_ms, double a_x = 0, double a_y = 0, double a_z = 0, bool a_menu = false)
		{
			const uint32_t start = told;
			for (const double end = now + a_seconds; now < end;) {
				at[0] += float(a_x * a_ms / 1000), at[1] += float(a_y * a_ms / 1000), at[2] += float(a_z * a_ms / 1000);
				Frame(a_ms, a_menu);
			}
			return told - start;
		}
		void Put(float a_x, float a_y, float a_z) { at[0] = a_x, at[1] = a_y, at[2] = a_z; }
	};

	void Mul(const double (&a_v)[4], const float (&a_m)[4][4], double (&a_out)[4])
	{
		for (int j = 0; j < 4; ++j)
			a_out[j] = a_v[0] * a_m[0][j] + a_v[1] * a_m[1][j] + a_v[2] * a_m[2][j] + a_v[3] * a_m[3][j];
	}
}

int main()
{
	// Standing still in the Rift with the shadows' camera in the last buffer: the fault of 2026-12-23
	{
		Game g;
		g.Move(20, 16, 0, 0, 0, true);  // the main menu and the first loading screen
		g.Move(30, 16);
		Check(g.told == 1, "DLSS forgets once, when it draws its first picture");
		const uint32_t start = g.told, oldStart = g.oldTold, frames = g.frames;
		g.Move(60, 16);
		Check(g.told == start, "standing still it never forgets");
		Check((g.oldTold - oldStart) * 10 > (g.frames - frames) * 4, "the rule before forgot on more than 400 of 1,000 pictures of the very same frames");
		Check(g.warned == 0, "and there is nothing to say in the log");

		// Everything a player does
		Check(g.Move(20, 16, 370) == 0, "running");
		Check(g.Move(20, 16, 500, 700) == 0, "riding");
		Check(g.Move(20, 100, 0, 2000) == 0, "a dragon at 10 frames a second");
		Check(g.Move(8, 16, 0, 0, -3500) == 0, "falling");
		Check(g.Move(8, 66, 0, 0, -3500) == 0, "falling at 15 frames a second");
		g.Put(g.at[0] - 420, g.at[1] + 330, g.at[2] + 160);
		Check(!g.Frame() && g.Move(1, 16) == 0, "from first person to third, zoomed all the way out");
		g.Put(g.at[0] + 420, g.at[1] - 330, g.at[2] - 160);
		Check(!g.Frame() && g.Move(1, 16) == 0, "and back");
		Check(!g.Frame(700) && g.Move(5, 16) == 0, "a menu that takes 0.7 s to open");
		Check(g.warned == 0, "nothing of it is worth a line in the log");

		// A cut, a teleport without a loading screen, and back
		g.Put(g.at[0] + 1500, g.at[1], g.at[2]);
		Check(g.Frame() && g.Move(5, 16) == 0, "a camera that cuts to somewhere else: once");
		const float stood = g.at[0];
		g.Put(-20000, 15000, 3000);
		Check(g.Frame() && g.Move(5, 16) == 0, "a teleport: once");
		Check(g.cut.from[0] == stood && g.cut.to[0] == -20000 && g.cut.to[2] == 3000, "and the log can say from where to where");

		// A loading screen, with DLSS held back until the game has settled
		uint32_t was = g.told;
		g.Move(3, 16, 0, 0, 0, true);
		g.Put(500, 600, 80);
		g.Move(20, 16);
		Check(g.told == was + 1, "a loading screen: once, when DLSS draws again");
		// The same with the whole load inside one frame and no menu seen, to a place that is near by its numbers alone
		was = g.told;
		g.Put(900, 700, 80);
		g.Frame(4200);
		g.Move(20, 16);
		Check(g.told == was + 1, "a load inside one frame, to a place near by its numbers: once");
	}
	// FSR goes on drawing all the while
	{
		Game g;
		g.waits = false;
		g.Move(20, 16, 0, 0, 0, true);
		const uint32_t menu = g.told;
		Check(menu == 1, "FSR forgets once in the main menu, not on every picture of it");
		Check(g.Move(60, 16) == 1, "and once when the world comes, not for as long as the game settles");
		g.Move(3, 16, 0, 0, 0, true);
		uint32_t was = g.told;
		g.Put(500, 600, 80);
		Check(g.Move(60, 16) == 1 && g.told == was + 1, "a loading screen: once when it goes");
		was = g.told;
		g.Put(90000, 700, 80);
		g.Frame(4200);
		g.Move(60, 16);
		Check(g.told == was + 1, "a load inside one frame, far away: once, though the jump and the long frame both speak of it");
		was = g.told;
		g.Put(90500, 700, 80);
		g.Frame(4200);
		g.Move(60, 16);
		Check(g.told == was + 1, "and near by its numbers: once");
		was = g.told;
		g.Put(-90500, 700, 80);
		g.Frame(16);
		g.Frame(4200);
		g.Move(60, 16);
		Check(g.told == was + 1, "a load after the frame has begun: its own picture jumps, and the next frame is the long one: once");
		Check(g.warned == 0, "no arrival is a line in the log");
		g.cut.Missed();
		Check(g.Frame() && !g.Frame(), "a picture that was drawn without it in between: once");
	}
	// A camera nobody knows
	{
		DovakarnHistory::Cut cut;
		const float here[3] = { 1, 2, 3 }, there[3] = { 90000, 2, 3 };
		Check(cut.Picture(false, here) && !cut.Picture(false, there), "without a camera only the first picture forgets");
		Check(!cut.Picture(true, there), "the first camera is no jump");
		Check(cut.Picture(true, here) && !cut.Expected(), "the next far one is, and nobody expected it");
	}
	// The count
	{
		DovakarnHistory::Count count;
		uint32_t said = 0;
		for (int i = 0; i < 5000; ++i)
			said += count.Told(i % 500 == 7, false);
		Check(said == 0 && count.pictures == 5000 && count.forgotten == 10, "two in a thousand are fine, and counted");
		for (int i = 0; i < 1000; ++i)
			said += count.Told(i < 3, false);
		Check(said == 1 && count.Over() == 3, "three are not");
		for (int i = 0; i < 1000; ++i)
			said += count.Told(i % 2 == 0, true);
		Check(said == 1, "what an arrival asks for is no fault");
		for (int i = 0; i < 14000; ++i)
			said += count.Told(i % 5 < 3, false);
		Check(said == 4 && count.Over() == 600 && count.Bad() == 15, "a fault that goes on is said for the 1st, 2nd, 4th and 8th thousand, not 15 times");
	}
	{
		// The log must say it whoever is to blame: the right rule, given the wrong camera
		DovakarnHistory::Cut cut;
		DovakarnHistory::Count count;
		uint32_t said = 0;
		for (int i = 0; i < 1000; ++i) {
			const float(&at)[3] = i % 5 == 1 ? kShadow : i % 5 == 3 ? kFlat : kMain;
			const bool forget = cut.Picture(true, at);
			said += count.Told(forget, cut.Expected());
		}
		Check(said == 1 && count.Over() > 700, "the fault of 2026-12-23 would have been in the log after the first thousand pictures");
	}
	{
		// ... and an arrival that never ends is a fault too
		DovakarnHistory::Cut cut;
		DovakarnHistory::Count count;
		uint32_t said = 0;
		for (int i = 0; i < 1000; ++i) {
			cut.Missed();
			said += count.Told(cut.Picture(true, kMain), cut.Expected());
		}
		Check(said == 1 && count.Over() == 999, "somebody who calls every picture an arrival is found out");
	}

	// The numbers themselves, from a running game
	{
		Entry list[3];
		std::memcpy(list, kGame, sizeof(list));
		const auto* hand = reinterpret_cast<const void*>(uintptr_t(1));
		const auto* main = reinterpret_cast<const void*>(uintptr_t(2));
		Check(DovakarnCamera::Find(list, 3, main) == &list[1], "the main camera is found, the entry with the upscaler's shift");
		Check(DovakarnCamera::Find(list, 1, main) == nullptr && DovakarnCamera::Find(list, 3, nullptr) == nullptr, "and only the main one");
		Entry alone[2] = { list[0], list[2] };
		Check(DovakarnCamera::Find(alone, 2, main) == &alone[1], "without an entry with the shift the other one does");
		Camera first, c;
		Check(DovakarnCamera::Read(*DovakarnCamera::Find(list, 3, hand), first) && first.at[0] == 0 && Near(first.at[2], 124.1, 0.1), "the first person's camera stands at 0, 0, 124");
		Check(DovakarnCamera::Read(list[1], c) && c.known, "the main camera is read");
		Check(Near(c.at[0], -742.739, 0.001) && Near(c.at[1], 1291.191, 0.001) && Near(c.before[1], 1291.235, 0.001), "where it is and was");
		Check(Near(c.right[0], 0.6819, 1e-3) && Near(c.right[2], 0, 1e-3) && c.up[2] > 0.7f && Near(c.ahead[2], -0.6713, 1e-3), "right is level, up is up, and it looks down");
		double cross[3];
		for (int i = 0; i < 3; ++i)
			cross[i] = double(c.right[(i + 1) % 3]) * c.ahead[(i + 2) % 3] - double(c.right[(i + 2) % 3]) * c.ahead[(i + 1) % 3];
		Check(Near(cross[0], c.up[0], 1e-3) && Near(cross[1], c.up[1], 1e-3) && Near(cross[2], c.up[2], 1e-3), "right times ahead is up, as in a world where z is up");
		Check(c.lens[2][0] == list[1].lensStill[2][0] && c.lens[2][0] != list[1].lens[2][0], "the lens is the one without the shift");

		// A place in the world: where this picture has it, sent through toBefore, is where last frame's picture had it
		double worst = 0, worstBack = 0;
		int seen = 0;
		for (double r = -1; r <= 1; r += 0.25)
			for (double u = -0.6; u <= 0.6; u += 0.2)
				for (double far : { 20.0, 300.0, 5000.0, 90000.0 }) {
					double place[3], here[4] = { 0, 0, 0, 1 }, was[4] = { 0, 0, 0, 1 }, clip[4], wanted[4], got[4], again[4];
					for (int i = 0; i < 3; ++i) {
						place[i] = c.at[i] + far * (c.ahead[i] + r * c.right[i] + u * c.up[i]);
						here[i] = place[i] - c.at[i], was[i] = place[i] - c.before[i];
					}
					Mul(here, list[1].allStill, clip);
					Mul(was, list[1].allStillBefore, wanted);
					Mul(clip, c.toBefore, got);
					Mul(got, c.fromBefore, again);
					if (clip[3] <= 0 || wanted[3] <= 0)
						continue;
					++seen;
					for (int i = 0; i < 2; ++i) {
						worst = std::fmax(worst, std::abs(got[i] / got[3] - wanted[i] / wanted[3]) * 1720);
						worstBack = std::fmax(worstBack, std::abs(again[i] / again[3] - clip[i] / clip[3]) * 1720);
					}
				}
		Check(seen > 200 && worst < 0.02, "a place goes from this picture to where the last one had it, within a fiftieth of a dot");
		Check(worstBack < 0.02, "and back");
		double centre[4] = { 0.3, 0.4, 0.9, 1 }, view[4], round[4];
		Mul(centre, c.back, view);
		Mul(view, c.lens, round);
		Check(Near(round[0] / round[3], 0.3, 1e-5) && Near(round[1] / round[3], 0.4, 1e-5), "back is the lens turned round");

		// What must not be believed
		Camera kept = c;
		Entry none{};
		Check(!DovakarnCamera::Read(none, kept) && kept.known && kept.at[0] == c.at[0], "an empty entry changes nothing");
		Entry young = list[1];
		std::memset(young.allStillBefore, 0, sizeof(young.allStillBefore));
		Check(DovakarnCamera::Read(young, kept) && kept.known && kept.toBefore[0][0] == 1 && kept.toBefore[3][3] == 1 && kept.toBefore[0][1] == 0, "a camera's very first frame has no frame before");
	}

	std::printf("history: %d checked, %d failed\n", checked, failed);
	return failed ? 1 : 0;
}
