#include "Dovakarn/CardWatch.h"

// Dovakarn (GPL-3.0, 2026-12-23): see CardWatch.h.

#include <d3d11_4.h>
#include <dxgi1_4.h>
#include <windows.h>
#include <winrt/base.h>

#include <array>
#include <atomic>
#include <cstdio>
#include <thread>
#include <utility>

extern "C"
{
	__declspec(dllexport) volatile int DovakarnCardPlant = 0;
}

namespace DovakarnCard
{
	namespace
	{
		constexpr const wchar_t* kMessage = L"Windows reset your graphics card and Skyrim cannot go on. Please start it again.";
		constexpr double kStill = 0.5;           // the engine has waited this long: look which part the card is at
		constexpr double kStillAgain = 1.0;      // and is still at the same one: say so (Windows resets the card after 2 seconds)
		constexpr double kSameWait = 0.1;        // two sleeps closer together than this belong to one wait
		constexpr double kReadMessage = 120.0;   // the game ends after this even when nobody read the message
		constexpr uint32_t kMarks = 64;          // more than four frames of them

		struct MarkOf
		{
			ID3D11Query* query = nullptr;
			Part part = Part::Count;
			uint64_t frame = 0;
		};

		Host host;
		// Kept for the whole run and never given back: at the game's end there may be no Direct3D left to give them to
		ID3D11Device* device = nullptr;
		ID3D11DeviceContext* context = nullptr;
		HANDLE gone = nullptr;
		std::atomic<bool> lost{ false };
		std::array<MarkOf, kMarks> marks;
		uint64_t marked = 0, frame = 0;
		DWORD drawing = 0;  // the thread that leaves the markers: only it may ask for them
		uint64_t started = 0;

		// The engine's wait. The render thread's, but for the last word it left, which Lost may read from another thread
		double waitBegan = 0.0, waitLast = -1.0;
		uint64_t stoodAt = UINT64_MAX;
		bool looked = false, told = false;
		std::atomic<Part> stoodIn{ Part::Count };

		double Now()
		{
			static const double perSecond = [] { LARGE_INTEGER f; QueryPerformanceFrequency(&f); return double(f.QuadPart); }();
			LARGE_INTEGER t;
			QueryPerformanceCounter(&t);
			return double(t.QuadPart) / perSecond;
		}

		template <class... Args>
		std::string Words(const char* a_format, Args... a_args)
		{
			char text[600];
			std::snprintf(text, sizeof(text), a_format, a_args...);
			return text;
		}

		void Log(const std::string& a_line, bool a_bad)
		{
			if (host.log)
				host.log(a_line.c_str(), a_bad);
		}

		const char* Reason(HRESULT a_reason)
		{
			switch (a_reason) {
			case DXGI_ERROR_DEVICE_HUNG:
				return "the card did not finish something this game sent it (DEVICE_HUNG)";
			case DXGI_ERROR_DEVICE_RESET:
				return "the card was reset, because of this game or of another program (DEVICE_RESET)";
			case DXGI_ERROR_DEVICE_REMOVED:
				return "the card was taken away: its driver was changed or stopped (DEVICE_REMOVED)";
			case DXGI_ERROR_DRIVER_INTERNAL_ERROR:
				return "the card's driver failed (DRIVER_INTERNAL_ERROR)";
			case DXGI_ERROR_INVALID_CALL:
				return "the card was sent something it cannot do (INVALID_CALL)";
			default:
				return "no reason that is known";
			}
		}

		// The oldest marker the card has not come to yet, UINT64_MAX when it has come to all of them. Never flushes
		uint64_t FirstOpen()
		{
			for (uint64_t n = marked > kMarks ? marked - kMarks : 0; n < marked; ++n) {
				auto& m = marks[n % kMarks];
				if (m.query && context->GetData(m.query, nullptr, 0, D3D11_ASYNC_GETDATA_DONOTFLUSH) != S_OK)
					return n;
			}
			return UINT64_MAX;
		}

		// FNV-1a over the folder's UTF-16, small letters, no slash at the end: how the launcher knows its own game's report
		// (skyrp skymp5-launcher/src/crashReports.js folderMark, skyrim-platform FreezeWatchRules.h FolderMark)
		uint64_t FolderMark(std::wstring a_path)
		{
			while (!a_path.empty() && (a_path.back() == L'\\' || a_path.back() == L'/'))
				a_path.pop_back();
			uint64_t h = 0xcbf29ce484222325ull;
			for (wchar_t c : a_path) {
				c = c == L'/' ? L'\\' : c;
				c = c >= L'A' && c <= L'Z' ? static_cast<wchar_t>(c + 32) : c;
				for (const uint8_t b : { static_cast<uint8_t>(c & 0xff), static_cast<uint8_t>(c >> 8) })
					h = (h ^ b) * 0x100000001b3ull;
			}
			return h;
		}

		void WriteReport(HRESULT a_reason, const std::string& a_part, const std::string& a_scene, const std::string& a_memory)
		{
			if (host.reportFolder.empty())
				return;
			SYSTEMTIME t;
			GetLocalTime(&t);
			wchar_t name[80];
			std::swprintf(name, std::size(name), L"\\freeze-%04u-%02u-%02u-%02u-%02u-%02u.log", t.wYear, t.wMonth, t.wDay, t.wHour, t.wMinute, t.wSecond);
			const HANDLE file = CreateFileW((host.reportFolder + name).c_str(), GENERIC_WRITE, FILE_SHARE_READ, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
			if (file == INVALID_HANDLE_VALUE)
				return;
			// The words before the colon and the first line are what the launcher and the backend read: change them together
			std::string text = Words("Skyrim froze \"FREEZE_CARD\" at Graphics card (%s)+0\n", a_part.c_str());
			text += Words("Windows reset the graphics card and the game was ended: %s, 0x%08X.\n\nPROCESS INFO:\n", Reason(a_reason), static_cast<unsigned>(a_reason));
			text += Words("\tStood still, seconds: %06d (the game was ended at once)\n", 0);
			text += Words("\tThe game had run, seconds: %llu\n", (GetTickCount64() - started) / 1000);
			text += Words("\tThe card did not finish: %s\n", a_part.c_str());
			text += "\tDrawn: " + a_scene + "\n\tThe card's memory: " + a_memory + "\n";
			text += Words("\tProcess: %lu\n", GetCurrentProcessId());
			text += Words("\tGame folder: %016llX\n", FolderMark(host.gameFolder));
			DWORD written = 0;
			WriteFile(file, text.data(), static_cast<DWORD>(text.size()), &written, nullptr);
			FlushFileBuffers(file);
			CloseHandle(file);
		}

		[[noreturn]] void Park()
		{
			for (;;)
				Sleep(1000);
		}

		void Lost(const char* a_seenBy, bool a_planted)
		{
			const HRESULT reason = a_planted ? DXGI_ERROR_DEVICE_HUNG : device->GetDeviceRemovedReason();
			if (reason == S_OK)
				return;  // the card is still there, whatever was answered
			if (lost.exchange(true))
				Park();  // another thread is ending the game: this one touches nothing any more

			const Part in = stoodIn;
			const std::string part = in == Part::Count ? "not known" : Name(in);
			const std::string scene = host.scene ? host.scene() : "not known", memory = Memory();
			Log(Words("Windows reset the graphics card and the game ends: %s, 0x%08X%s. Seen by: %s", Reason(reason), static_cast<unsigned>(reason), a_planted ? " (PLANTED, the card is fine)" : "", a_seenBy), true);
			Log("The part of the frame the card did not finish: " + part, true);
			Log("Drawn: " + scene + ". The card's memory: " + memory, true);
			WriteReport(reason, part, scene, memory);

			if (host.showMessage) {
				ClipCursor(nullptr);
				std::atomic<bool> read{ false };
				std::thread([&read] {
					if (host.message)
						host.message(kMessage);
					else
						MessageBoxW(nullptr, kMessage, L"Dovakarn", MB_OK | MB_ICONERROR | MB_SETFOREGROUND | MB_TOPMOST);
					read = true;
				}).detach();
				for (const double from = Now(); !read && Now() - from < kReadMessage;) {
					if (host.alive)
						host.alive();
					Sleep(500);
				}
			}
			if (host.end)
				host.end();
			else
				TerminateProcess(GetCurrentProcess(), 1);
			Park();
		}
	}

	const char* Name(Part a_part)
	{
		switch (a_part) {
		case Part::Shadows:
			return "shadow maps";
		case Part::EarlyFeatures:
			return "features after the shadow maps";
		case Part::Depth:
			return "depth pass";
		case Part::BeforeLit:
			return "features before the lit scene";
		case Part::Lit:
			return "lit scene";
		case Part::BouncedLight:
			return "bounced light";
		case Part::Composite:
			return "deferred composite";
		case Part::WaterSky:
			return "water, sky and effects";
		case Part::Upscaler:
			return "DLSS or FSR";
		case Part::PostEffects:
			return "last picture passes";
		case Part::Interface:
			return "menus and overlay";
		default:
			return "not known";
		}
	}

	std::string Memory()
	{
		winrt::com_ptr<IDXGIDevice> dxgi;
		winrt::com_ptr<IDXGIAdapter> adapter;
		winrt::com_ptr<IDXGIAdapter3> adapter3;
		DXGI_QUERY_VIDEO_MEMORY_INFO info{};
		if (!device || FAILED(device->QueryInterface(IID_PPV_ARGS(dxgi.put()))) || FAILED(dxgi->GetAdapter(adapter.put())) ||
			FAILED(adapter->QueryInterface(IID_PPV_ARGS(adapter3.put()))) || FAILED(adapter3->QueryVideoMemoryInfo(0, DXGI_MEMORY_SEGMENT_GROUP_LOCAL, &info)))
			return "not known";
		return Words("%llu MB used, %llu MB allowed", info.CurrentUsage >> 20, info.Budget >> 20);
	}

	void Start(ID3D11Device* a_device, ID3D11DeviceContext* a_context, Host a_host)
	{
		if (!a_device || !a_context || device)
			return;
		host = std::move(a_host);
		device = a_device;
		context = a_context;
		device->AddRef();
		context->AddRef();
		started = GetTickCount64();

		winrt::com_ptr<ID3D11Device4> device4;
		DWORD cookie = 0;
		gone = CreateEventW(nullptr, TRUE, FALSE, nullptr);
		const bool registered = gone && SUCCEEDED(a_device->QueryInterface(IID_PPV_ARGS(device4.put()))) && SUCCEEDED(device4->RegisterDeviceRemovedEvent(gone, &cookie));
		if (gone)
			std::thread([] {
				WaitForSingleObject(gone, INFINITE);
				Lost("Windows", DovakarnCardPlant == 3);
			}).detach();
		Log(Words("the graphics card is watched%s; markers in the frame %s", registered ? "" : " (Windows does not tell of a reset here: Present and the engine's wait do)", host.marks ? "on" : "off"), false);
	}

	void Mark(Part a_part)
	{
		if (!device || !host.marks)
			return;
		auto& m = marks[marked % kMarks];
		if (!m.query) {
			const D3D11_QUERY_DESC desc{ D3D11_QUERY_EVENT, 0 };
			if (FAILED(device->CreateQuery(&desc, &m.query)))
				return;
		}
		m.part = a_part;
		m.frame = frame;
		context->End(m.query);
		drawing = GetCurrentThreadId();
		++marked;
	}

	void Presented(HRESULT a_answer)
	{
		if (!device)
			return;
		if (lost)
			Park();
		if (told) {
			Log(Words("the card went on by itself after %.1f s", Now() - waitBegan), false);
			told = false;
			stoodIn = Part::Count;
		}
		++frame;
		const int plant = DovakarnCardPlant;
		if (plant == 3)
			SetEvent(gone);
		if (plant == 1 || a_answer == DXGI_ERROR_DEVICE_REMOVED || a_answer == DXGI_ERROR_DEVICE_RESET || a_answer == DXGI_ERROR_DEVICE_HUNG || a_answer == DXGI_ERROR_DRIVER_INTERNAL_ERROR) {
			Lost("Present", plant == 1);
			static bool said = false;
			if (!std::exchange(said, true))
				Log(Words("Present answered 0x%08X, but the card is still there", static_cast<unsigned>(a_answer)), true);
		}
	}

	void EngineWaits(DWORD a_ms)
	{
		Sleep(a_ms);
		if (!device)
			return;
		if (lost)
			Park();
		if (const bool plant = DovakarnCardPlant == 2; plant || device->GetDeviceRemovedReason() != S_OK)
			Lost("the engine's wait for the card", plant);

		const double now = Now();
		if (now - waitLast > kSameWait) {
			waitBegan = now;
			looked = false;
		}
		waitLast = now;
		if (told || !host.marks || drawing != GetCurrentThreadId() || now - waitBegan < (looked ? kStillAgain : kStill))
			return;
		const uint64_t at = FirstOpen();
		if (!looked) {
			looked = true;
			stoodAt = at;
			return;
		}
		if (at != stoodAt) {  // it moves: a long frame, not a card that stands still
			waitBegan = now;
			looked = false;
			return;
		}
		told = true;
		if (at == UINT64_MAX) {
			Log(Words("the engine has waited %.1f s for the card, which has done everything up to the last marker (%s)", now - waitBegan, marked ? Name(marks[(marked - 1) % kMarks].part) : "none"), true);
			return;
		}
		const auto& m = marks[at % kMarks];
		stoodIn = m.part;
		Log(Words("the card has stood still for %.1f s in: %s, %llu frames before the one being made. The card's memory: %s", now - waitBegan, Name(m.part), frame - m.frame, Memory().c_str()), true);
	}
}
