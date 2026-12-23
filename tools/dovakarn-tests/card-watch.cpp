// Dovakarn (GPL-3.0, 2026-12-23): tries the card watch (src/Dovakarn/CardWatch.h) without the game, on Windows' software card
// (WARP) through Direct3D 12, whose device can really be taken away (ID3D12Device5::RemoveDevice) and whose work can really be
// held up (a fence). The PC's own graphics card is never touched. Built and run by itself:
//   cl /nologo /std:c++20 /DNOMINMAX /EHsc /W4 /WX /I src tools\dovakarn-tests\card-watch.cpp src\Dovakarn\CardWatch.cpp
//      /Fe:card-watch.exe d3d11.lib d3d12.lib dxgi.lib user32.lib windowsapp.lib
// in an empty folder. Every case is a process of its own, because the watch ends the process. Exit code 0: all held.

#include "Dovakarn/CardWatch.h"

#include <d3d11on12.h>
#include <d3d12.h>
#include <dxgi1_4.h>
#include <windows.h>
#include <winrt/base.h>

#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <regex>
#include <string>

using DovakarnCard::Part;
namespace fs = std::filesystem;

namespace
{
	int failed = 0, checked = 0;
	void Check(bool a_held, const std::string& a_what)
	{
		++checked;
		if (!a_held) {
			++failed;
			std::printf("FAILED: %s\n", a_what.c_str());
		}
	}

	void Append(const char* a_file, const std::string& a_line) { std::ofstream(a_file, std::ios::app | std::ios::binary) << a_line << "\n"; }
	std::string Read(const fs::path& a_file)
	{
		std::ifstream in(a_file, std::ios::binary);
		return { std::istreambuf_iterator<char>(in), {} };
	}

	struct Card
	{
		winrt::com_ptr<ID3D12Device> device12;
		winrt::com_ptr<ID3D12CommandQueue> queue;
		winrt::com_ptr<ID3D12Fence> fence;
		winrt::com_ptr<ID3D11Device> device;
		winrt::com_ptr<ID3D11DeviceContext> context;
		winrt::com_ptr<ID3D11Query> buffer;  // the engine's own query, for its next buffer
		winrt::com_ptr<ID3D11RenderTargetView> picture;

		Card()
		{
			winrt::com_ptr<IDXGIFactory4> factory;
			winrt::com_ptr<IDXGIAdapter> warp;
			winrt::check_hresult(CreateDXGIFactory1(IID_PPV_ARGS(factory.put())));
			winrt::check_hresult(factory->EnumWarpAdapter(IID_PPV_ARGS(warp.put())));
			winrt::check_hresult(D3D12CreateDevice(warp.get(), D3D_FEATURE_LEVEL_11_0, IID_PPV_ARGS(device12.put())));
			const D3D12_COMMAND_QUEUE_DESC desc{ D3D12_COMMAND_LIST_TYPE_DIRECT, 0, D3D12_COMMAND_QUEUE_FLAG_NONE, 0 };
			winrt::check_hresult(device12->CreateCommandQueue(&desc, IID_PPV_ARGS(queue.put())));
			winrt::check_hresult(device12->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(fence.put())));
			IUnknown* queues[] = { queue.get() };
			winrt::check_hresult(D3D11On12CreateDevice(device12.get(), 0, nullptr, 0, queues, 1, 0, device.put(), context.put(), nullptr));
			const D3D11_QUERY_DESC query{ D3D11_QUERY_EVENT, 0 };
			winrt::check_hresult(device->CreateQuery(&query, buffer.put()));
			winrt::com_ptr<ID3D11Texture2D> texture;
			const CD3D11_TEXTURE2D_DESC size(DXGI_FORMAT_R8G8B8A8_UNORM, 256, 256, 1, 1, D3D11_BIND_RENDER_TARGET);
			winrt::check_hresult(device->CreateTexture2D(&size, nullptr, texture.put()));
			winrt::check_hresult(device->CreateRenderTargetView(texture.get(), nullptr, picture.put()));
		}
		void Remove()
		{
			Append("gone.txt", std::to_string(GetTickCount64()));
			device12.as<ID3D12Device5>()->RemoveDevice();
		}
		void HoldUp() { queue->Wait(fence.get(), 1); }
		void LetGo() { fence->Signal(1); }

		void Draw()
		{
			const float colour[4] = { 0.1f, 0.2f, 0.3f, 1.0f };
			context->ClearRenderTargetView(picture.get(), colour);
		}

		// A frame like the game's. The card is held up, or goes, in the middle of its lit scene
		void Frame(bool a_holdUp = false)
		{
			Draw();
			DovakarnCard::Mark(Part::Shadows);
			Draw();
			DovakarnCard::Mark(Part::Depth);
			if (a_holdUp) {
				context->Flush();
				HoldUp();
			}
			Draw();
			DovakarnCard::Mark(Part::Lit);
			Draw();
			DovakarnCard::Mark(Part::Interface);
			context->End(buffer.get());
			context->Flush();
		}
		// BSGraphics::Renderer::MapDynamicTriShapeDynamicData's wait, as the engine has it (a_watched: with our hook on its Sleep)
		void EngineWait(bool a_watched = true)
		{
			// Direct3D 11 answers DEVICE_REMOVED from then on. The one on top of Direct3D 12 says "done" instead, because a lost
			// card ends every wait there: the answer the game gets is put in its place
			BOOL done = FALSE;
			while (context->GetData(buffer.get(), &done, sizeof(done), 0) != S_OK || device->GetDeviceRemovedReason() != S_OK) {
				if (a_watched)
					DovakarnCard::EngineWaits(1);
				else
					Sleep(1);
			}
		}
	};

	int Case(const std::string& a_name)
	{
		Card card;
		DovakarnCard::Host host;
		host.log = [](const char* a_line, bool a_bad) { Append("log.txt", (a_bad ? "BAD " : "    ") + std::string(a_line)); };
		host.scene = [] { return std::string("DLSS (quality mode 1), 2293x960 to 3440x1440"); };
		host.alive = [] { Append("alive.txt", "1"); };
		host.message = [](const wchar_t* a_text) { Append("message.txt", winrt::to_string(a_text)); Sleep(1200); };
		host.reportFolder = fs::current_path().wstring();
		host.gameFolder = L"C:/Dovakarn/Game/";
		host.showMessage = a_name != "quiet";
		if (a_name != "engine-old")
			DovakarnCard::Start(card.device.get(), card.context.get(), host);

		for (int i = 0; i < 80; ++i) {
			card.Frame();
			card.EngineWait();
			DovakarnCard::Presented(S_OK);
		}
		if (a_name == "fine")
			return 0;
		if (a_name == "present-lies") {  // an answer that names a reset while the card is there ends nothing
			for (int i = 0; i < 50; ++i)
				DovakarnCard::Presented(DXGI_ERROR_DEVICE_RESET);
			Sleep(500);
			return 0;
		}
		if (a_name == "plant-present" || a_name == "plant-engine" || a_name == "plant-windows") {
			Append("gone.txt", std::to_string(GetTickCount64()));
			DovakarnCardPlant = a_name == "plant-present" ? 1 : a_name == "plant-engine" ? 2 : 3;
			for (int i = 0; i < 300; ++i) {
				card.Frame();
				if (a_name == "plant-engine")
					DovakarnCard::EngineWaits(1);
				DovakarnCard::Presented(S_OK);
				Sleep(10);
			}
			return 0;
		}
		if (a_name == "slow") {  // the card stands for two seconds and goes on by itself
			card.Frame(true);
			std::thread([&] { Sleep(2000); card.LetGo(); }).detach();
			card.EngineWait();
			DovakarnCard::Presented(S_OK);
			for (int i = 0; i < 50; ++i) {
				card.Frame();
				card.EngineWait();
				DovakarnCard::Presented(S_OK);
			}
			return 0;
		}
		if (a_name == "engine" || a_name == "engine-old" || a_name == "quiet") {  // stands still, then Windows takes it away: 16:39:41
			card.Frame(true);
			std::thread([&] { Sleep(2000); card.Remove(); }).detach();
			card.EngineWait(a_name != "engine-old");
			return 0;
		}
		if (a_name == "elsewhere") {  // the card goes while the game is busy with something that never asks it
			card.Remove();
			Sleep(10000);
			return 0;
		}
		if (a_name == "present") {  // and everybody sees it at once
			card.Remove();
			DovakarnCard::Presented(DXGI_ERROR_DEVICE_REMOVED);
			return 0;
		}
		return 9;
	}

	struct Ran
	{
		bool stood = false;  // still running after the time allowed
		DWORD code = 0;
		double seconds = 0.0;  // from the card's end to the game's
		std::string log, message, report, alive;
		int reports = 0;
	};
	Ran Run(const std::wstring& a_self, const std::string& a_name, DWORD a_allowed = 40000)
	{
		const fs::path folder = fs::current_path() / ("case-" + a_name);
		fs::remove_all(folder);
		fs::create_directories(folder);
		std::wstring line = L"\"" + a_self + L"\" " + std::wstring(a_name.begin(), a_name.end());
		STARTUPINFOW si{ sizeof(si) };
		PROCESS_INFORMATION pi{};
		Ran ran;
		if (!CreateProcessW(nullptr, line.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW, nullptr, folder.c_str(), &si, &pi))
			return ran;
		ran.stood = WaitForSingleObject(pi.hProcess, a_allowed) == WAIT_TIMEOUT;
		const ULONGLONG ended = GetTickCount64();
		if (ran.stood) {
			TerminateProcess(pi.hProcess, 77);
			WaitForSingleObject(pi.hProcess, INFINITE);
		}
		GetExitCodeProcess(pi.hProcess, &ran.code);
		CloseHandle(pi.hProcess);
		CloseHandle(pi.hThread);
		if (const auto gone = Read(folder / "gone.txt"); !gone.empty())
			ran.seconds = double(ended - std::stoull(gone)) / 1000.0;
		ran.log = Read(folder / "log.txt");
		ran.message = Read(folder / "message.txt");
		ran.alive = Read(folder / "alive.txt");
		for (const auto& e : fs::directory_iterator(folder))
			if (std::regex_match(e.path().filename().string(), std::regex(R"(freeze-\d{4}-\d\d-\d\d-\d\d-\d\d-\d\d\.log)"))) {
				++ran.reports;
				ran.report = Read(e.path());
			}
		return ran;
	}
	bool Has(const std::string& a_text, const std::string& a_part) { return a_text.find(a_part) != std::string::npos; }
}

int main(int argc, char** argv)
{
	if (argc > 1) {
		try {
			return Case(argv[1]);
		} catch (const winrt::hresult_error& e) {
			Append("log.txt", "TEST: " + winrt::to_string(e.message()));
			return 8;
		}
	}
	wchar_t self[MAX_PATH]{};
	GetModuleFileNameW(nullptr, self, MAX_PATH);
	const std::string kMessage = "Windows reset your graphics card and Skyrim cannot go on. Please start it again.\n";

	for (const char* name : { "fine", "present-lies", "slow" }) {
		const auto r = Run(self, name);
		const std::string n = name;
		Check(!r.stood && r.code == 0, n + ": the game goes on (code " + std::to_string(r.code) + ")");
		Check(r.message.empty() && r.reports == 0 && r.alive.empty(), n + ": no message and no report");
		if (n == "fine")
			Check(!Has(r.log, "BAD"), "fine: not a word in the log: " + r.log);
		if (n == "present-lies")
			Check(Has(r.log, "Present answered 0x887A0007, but the card is still there") && r.log.find("Present answered") == r.log.rfind("Present answered"), "present-lies: said once: " + r.log);
		if (n == "slow") {
			Check(Has(r.log, "the card has stood still for") && Has(r.log, "in: lit scene"), "slow: the log names the part: " + r.log);
			Check(Has(r.log, "the card went on by itself after"), "slow: and that it went on: " + r.log);
		}
	}

	// What the game does today: it stands there for ever
	const auto old = Run(self, "engine-old", 20000);
	Check(old.stood && old.seconds > 5.0 && old.reports == 0 && old.message.empty(), "engine-old: without the watch the engine's wait never ends (this is the frozen window)");

	for (const char* name : { "plant-present", "plant-engine", "plant-windows", "engine", "elsewhere", "present", "quiet" }) {
		const auto r = Run(self, name);
		const std::string n = name;
		const bool planted = n.rfind("plant", 0) == 0;
		Check(!r.stood && r.code == 1, n + ": the process ends by itself (code " + std::to_string(r.code) + ")");
		Check(r.seconds > 0.0 && r.seconds < 5.0, n + ": at once, " + std::to_string(r.seconds) + " s");
		Check(r.message == (n == "quiet" ? "" : kMessage), n + ": one message, in plain words: " + r.message);
		Check((n == "quiet") == r.alive.empty(), n + ": while it is up the freeze watch is told that the game lives");
		Check(r.reports == 1, n + ": one report, " + std::to_string(r.reports));
		Check(r.log.find("Windows reset the graphics card") != std::string::npos && r.log.find("Windows reset the graphics card") == r.log.rfind("Windows reset the graphics card"), n + ": the log says it once: " + r.log);
		Check(Has(r.log, "PLANTED") == planted, n + ": a planted answer is called one");
		Check(Has(r.log, "Drawn: DLSS (quality mode 1), 2293x960 to 3440x1440"), n + ": the log says what was drawn");
		// The words the launcher and the backend read (skyrp skymp5-launcher/src/crashReports.js, skymp5-backend/sources/crashSignature.js)
		Check(std::regex_search(r.report, std::regex(R"re(^Skyrim froze "(FREEZE_[A-Z]{2,12})" at (?:(\S[^+\t]{0,79}?)\+([0-9A-F]{1,16})))re")), n + ": the report's first line is one the backend reads: " + r.report.substr(0, 90));
		// (what the launcher's folderMark makes of C:/Dovakarn/Game/)
		Check(Has(r.report, "\tGame folder: AACD239830609520\n"), n + ": the report names the game's folder as the launcher's number");
		if (n == "engine" || n == "quiet") {
			Check(Has(r.log, "Seen by: the engine's wait for the card") || Has(r.log, "Seen by: Windows"), n + ": who saw it: " + r.log);
			Check(Has(r.report, "FREEZE_CARD\" at Graphics card (lit scene)+0"), n + ": the report names the part the card stood in: " + r.report.substr(0, 90));
		}
	}
	std::printf("%d checks, %d failed\n", checked, failed);
	return failed ? 1 : 0;
}
