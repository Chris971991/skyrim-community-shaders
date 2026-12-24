#include "Dovakarn/FarLamps.h"

// Dovakarn fork of Community Shaders 1.8.3 (GPL-3.0): see Dovakarn/FarLamps.h for what this is and its switches.

#include "Buffer.h"
#include "Dovakarn/FarLampsMap.h"
#include "DovakarnShadows.h"
#include "Features/Look.h"
#include "Globals.h"
#include "State.h"
#include "Utils/D3D.h"
#include "Utils/Game.h"

#include "RE/B/BSResourceNiBinaryStream.h"
#include "RE/E/ExtraLight.h"

#include <thread>

namespace DovakarnFarLamps
{
	namespace
	{
		constexpr const wchar_t* kPointShader = L"Data\\Shaders\\FarShade\\FarLampPoints.hlsl";
		constexpr const wchar_t* kFiles[] = { L"Data\\Shaders\\FarShade\\FarCompositeCS.hlsl", L"Data\\Shaders\\FarShade\\FarLamps.hlsli", kPointShader };
		constexpr float kLively = 24000;     // units: lamps nearer than this are worked out in every frame, the others in turn
		constexpr uint32_t kTurns = 16;      // frames for all of the others
		constexpr uint32_t kLookEvery = 8;   // frames between two looks at what the game has loaded

		struct Switches
		{
			float lamps = 0, points = 0;
			bool operator==(const Switches&) const = default;
		};

		// One world's lamps as the card has them
		struct World
		{
			std::string name;  // the world this was asked for
			File file;
			int here = -1;                    // which of the file's worlds that is
			std::vector<uint32_t> burning;    // numbers in file.lamps, in the order the card has them
			std::vector<uint32_t> shown;      // numbers in file.points
			Grid grid;

			std::vector<RE::FormID> lampForms;   // by file.lamps' number, 0: that plugin is not loaded
			std::vector<uint8_t> loaded, out;    // by file.lamps' number: the game has made its light; somebody switched it off
			std::vector<LampLight> lights;       // by burning's order
			std::vector<uint32_t> lively;        // of burning's order
			std::vector<uint32_t> close;          // of burning's order: those the game may burn itself
			RE::NiPoint3 livelyAt{ 1e30f, 0, 0 };
			std::vector<PointLight> points;

			winrt::com_ptr<ID3D11Buffer> squares, list, places, lightBuffer, pointBuffer;
			winrt::com_ptr<ID3D11ShaderResourceView> squaresSRV, listSRV, placesSRV, lightSRV, pointSRV;
			uint32_t pointCount = 0, pointsFilled = 0;  // how many are alight, and in which frame that was seen
		};

		Switches switches;
		bool filesThere = false;
		uint32_t seenRereads = ~0u;

		std::mutex lock;                 // guards arrived
		std::shared_ptr<World> arrived;  // from the loading thread
		std::atomic<bool> loading{ false };
		std::shared_ptr<World> world;
		std::unordered_set<std::string> none;  // worlds without lamps

		bool active = false;  // the lamps are added this frame
		bool drawPoints = false;
		bool roadsOut = false;
		float hour[4]{ 0, 1, 0, 0 };
		float night = 0;     // how much of the far darkness is taken back
		float byDay = 1;     // what is left of far lamps: nothing in full sun, where nobody could tell
		uint32_t frame = 0;
		bool all = true;     // every lamp is worked out now, not in turns
		std::vector<std::array<float, 3>> tints;

		struct Cells
		{
			std::array<std::pair<int, int>, 121> at;
			size_t count = 0;
			bool Has(const float (&a_at)[3]) const
			{
				const std::pair cell{ static_cast<int>(std::floor(a_at[0] / 4096)), static_cast<int>(std::floor(a_at[1] / 4096)) };
				return std::find(at.begin(), at.begin() + count, cell) != at.begin() + count;
			}
			bool operator==(const Cells& a) const { return count == a.count && std::equal(at.begin(), at.begin() + count, a.at.begin()); }
		} cells;

		std::unique_ptr<ConstantBuffer> lampsCB, pointsCB;
		winrt::com_ptr<ID3D11VertexShader> pointVS;
		winrt::com_ptr<ID3D11PixelShader> pointPS;
		winrt::com_ptr<ID3D11BlendState> adding;
		winrt::com_ptr<ID3D11DepthStencilState> behind;
		winrt::com_ptr<ID3D11RasterizerState> bothSides;
		bool shadersTried = false;

		Switches Read()
		{
			// The player's own file, else the server's, else off; nonsense is off too
			const auto number = [](const char* a_key, float a_max) {
				for (const char* path : { DovakarnShadows::kIniPath, DovakarnShadows::kServerIniPath }) {
					char text[32]{};
					GetPrivateProfileStringA("Look", a_key, "", text, sizeof(text), path);
					char* end = text;
					const float value = std::strtof(text, &end);
					if (end != text)
						return value >= 0 && value <= a_max ? value : 0.0f;
				}
				return 0.0f;
			};
			return { number("FarLamps", 1), number("FarLampPoints", 2) };
		}

		// The world we are in, and the one whose land is drawn there: a walled town shows Tamriel's
		std::pair<std::string, std::string> WorldNames()
		{
			auto* tes = globals::game::tes;
			auto* space = tes ? tes->GetRuntimeData2().worldSpace : nullptr;
			if (!space || tes->interiorCell)
				return {};
			const auto name = [](RE::TESWorldSpace* a_space) { const char* n = a_space->GetFormEditorID(); return std::string(n ? n : ""); };
			const auto here = name(space);
			while (space->parentWorld && space->parentUseFlags.all(RE::TESWorldSpace::ParentUseFlag::kUseLandData, RE::TESWorldSpace::ParentUseFlag::kUseLODData))
				space = space->parentWorld;
			return { here, name(space) };
		}

		bool ReadFile(const std::string& a_world, File& a_file)
		{
			const auto path = std::format("textures\\dovakarn\\farshade\\{}.lamps", a_world);
			RE::BSResourceNiBinaryStream stream(path);  // loose, or out of an archive
			if (!stream.good())
				return false;
			Head head{};
			if (!stream.read(reinterpret_cast<char*>(&head), sizeof(head)) || !head.Fits()) {
				logger::error("[Dovakarn far lamps] {} is not a file this version reads", path);
				return false;
			}
			std::vector<uint8_t> bytes(head.Bytes());
			std::memcpy(bytes.data(), &head, sizeof(head));
			const auto rest = static_cast<uint32_t>(bytes.size() - sizeof(head));
			if ((rest && !stream.read(reinterpret_cast<char*>(bytes.data() + sizeof(head)), rest)) || !a_file.Read(bytes.data(), bytes.size())) {
				logger::error("[Dovakarn far lamps] {} is cut short or damaged", path);
				return false;
			}
			return true;
		}

		winrt::com_ptr<ID3D11Buffer> Make(const void* a_data, size_t a_bytes, DXGI_FORMAT a_format, uint32_t a_stride, winrt::com_ptr<ID3D11ShaderResourceView>& a_view, const char* a_name)
		{
			// a_data null: written by us as things change. a_format unknown: a structured buffer
			const bool structured = a_format == DXGI_FORMAT_UNKNOWN;
			D3D11_BUFFER_DESC desc{ .ByteWidth = static_cast<UINT>(a_bytes), .Usage = a_data ? D3D11_USAGE_IMMUTABLE : D3D11_USAGE_DYNAMIC, .BindFlags = D3D11_BIND_SHADER_RESOURCE,
				.CPUAccessFlags = a_data ? 0u : static_cast<UINT>(D3D11_CPU_ACCESS_WRITE), .MiscFlags = structured ? static_cast<UINT>(D3D11_RESOURCE_MISC_BUFFER_STRUCTURED) : 0u,
				.StructureByteStride = structured ? a_stride : 0u };
			D3D11_SUBRESOURCE_DATA from{ a_data, 0, 0 };
			winrt::com_ptr<ID3D11Buffer> buffer;
			DX::ThrowIfFailed(globals::d3d::device->CreateBuffer(&desc, a_data ? &from : nullptr, buffer.put()));
			D3D11_SHADER_RESOURCE_VIEW_DESC view{ .Format = a_format, .ViewDimension = D3D11_SRV_DIMENSION_BUFFER };
			view.Buffer.FirstElement = 0;
			view.Buffer.NumElements = static_cast<UINT>(a_bytes / a_stride);
			DX::ThrowIfFailed(globals::d3d::device->CreateShaderResourceView(buffer.get(), &view, a_view.put()));
			Util::SetResourceName(buffer.get(), a_name);
			return buffer;
		}

		template <class T>
		void Write(ID3D11Buffer* a_buffer, const std::vector<T>& a_data)
		{
			D3D11_MAPPED_SUBRESOURCE to{};
			if (a_data.empty() || FAILED(globals::d3d::context->Map(a_buffer, 0, D3D11_MAP_WRITE_DISCARD, 0, &to)))
				return;
			std::memcpy(to.pData, a_data.data(), a_data.size() * sizeof(T));
			globals::d3d::context->Unmap(a_buffer, 0);
		}

		// On its own thread
		void Load(std::string a_here, std::string a_land)
		{
			auto got = std::make_shared<World>();
			got->name = a_here;
			const auto begun = std::chrono::steady_clock::now();
			try {
				bool there = ReadFile(a_here, got->file);
				if (there && (got->file.head.flags & Head::kSee)) {
					const auto of = got->file.worlds[0].String();
					got->file = {};
					there = ReadFile(of, got->file);
				} else if (!there && a_land != a_here) {
					there = ReadFile(a_land, got->file);
				}
				const auto& file = got->file;
				if (there && !file.lamps.empty()) {
					got->here = file.World(a_here);
					got->burning = Choose(file.lamps, file.head.lampTwins, got->here);
					got->shown = Choose(file.points, file.head.pointTwins, got->here);
					got->grid.Build(file.lamps, got->burning);
					std::vector<LampPlace> places;
					for (const auto i : got->burning)
						places.push_back({ { file.lamps[i].at[0], file.lamps[i].at[1], file.lamps[i].at[2] }, file.lamps[i].reach });
					got->lights.resize(places.size());
					got->loaded.resize(file.lamps.size());
					got->out.resize(file.lamps.size());
					if (!places.empty() && !got->grid.list.empty()) {
						const auto& g = got->grid;
						got->squares = Make(g.squares.data(), g.squares.size() * 4, DXGI_FORMAT_R32_UINT, 4, got->squaresSRV, "DovakarnFarLamps::Squares");
						got->list = Make(g.list.data(), g.list.size() * 4, DXGI_FORMAT_R32_UINT, 4, got->listSRV, "DovakarnFarLamps::List");
						got->places = Make(places.data(), places.size() * sizeof(LampPlace), DXGI_FORMAT_R32G32B32A32_FLOAT, sizeof(LampPlace), got->placesSRV, "DovakarnFarLamps::Places");
						got->lightBuffer = Make(nullptr, places.size() * sizeof(LampLight), DXGI_FORMAT_R32G32B32A32_FLOAT, sizeof(LampLight), got->lightSRV, "DovakarnFarLamps::Lights");
						if (!got->shown.empty())
							got->pointBuffer = Make(nullptr, got->shown.size() * sizeof(PointLight), DXGI_FORMAT_UNKNOWN, sizeof(PointLight), got->pointSRV, "DovakarnFarLamps::Points");
					}
					logger::info("[Dovakarn far lamps] {}: {} lamps burn ({} in the file), {} points, {} x {} squares with at most {} lamps in one{}, read in {:.0f} ms", a_here, got->burning.size(),
						file.lamps.size(), got->shown.size(), got->grid.width, got->grid.height, got->grid.most, got->grid.over ? std::format(" ({} left out)", got->grid.over) : "",
						std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - begun).count());
				} else {
					logger::info("[Dovakarn far lamps] none for {}", a_here);
				}
			} catch (const std::exception& e) {
				logger::error("[Dovakarn far lamps] {}: {}", a_here, e.what());
				got->lightBuffer = nullptr;
			}
			{
				std::lock_guard guard(lock);
				arrived = std::move(got);
			}
			loading = false;
		}

		// The numbers the lamps have in this load order (on the game's thread: its list of plugins is read)
		void NameLamps(World& a_world)
		{
			auto* data = RE::TESDataHandler::GetSingleton();
			std::vector<std::string> plugins;
			std::vector<bool> there;
			for (const auto& p : a_world.file.plugins) {
				plugins.push_back(p.String());
				there.push_back(data && data->LookupModByName(plugins.back()));
			}
			for (const auto& lamp : a_world.file.lamps)
				a_world.lampForms.push_back(there[lamp.plugin] ? data->LookupFormID(lamp.form, plugins[lamp.plugin]) : 0);
		}

		// The time of day as the regions' colours take it, under any world's sky
		void SeeHour()
		{
			auto* sky = globals::game::sky;
			const auto* climate = sky ? sky->currentClimate : nullptr;
			if (!climate)
				return;
			const auto& timing = climate->timing;  // tens of minutes
			const auto h = DovakarnLook::HourOf(sky->currentGameHour, timing.sunrise.begin / 6.0f, timing.sunrise.end / 6.0f, timing.sunset.begin / 6.0f, timing.sunset.end / 6.0f);
			const float now[4]{ h.dawn, h.day, h.dusk, h.night };
			for (int i = 0; i < 4; ++i)
				all |= std::abs(now[i] - hour[i]) > 0.02f;  // somebody waited, or the world changed
			std::copy_n(now, 4, hour);
			// The look's own number for how much of a day there is; without the look, the hour's
			const auto& look = globals::features::look;
			const float daylight = look.Now().daylight > 0 ? look.Now().daylight : 0.0f;
			byDay = 1 - DovakarnLook::Smooth(0.85f, 1, daylight * std::clamp(look.Numbers().dayFire, 0.0f, 1.0f));
			night = h.night;
		}

		// Which cells the game has loaded, and which of our lamps it has made there
		void SeeLoaded(World& a_world)
		{
			Cells now;
			if (auto* tes = globals::game::tes; tes && tes->gridCells)
				for (uint32_t x = 0; x < tes->gridCells->length; ++x)
					for (uint32_t y = 0; y < tes->gridCells->length; ++y)
						if (auto* cell = tes->gridCells->GetCell(x, y); cell && cell->IsAttached() && now.count < now.at.size())
							if (const auto* at = cell->GetCoordinates())
								now.at[now.count++] = { at->cellX, at->cellY };
			const bool moved = !(now == cells);
			cells = now;
			if (moved) {
				a_world.close.clear();
				for (uint32_t n = 0; n < a_world.burning.size(); ++n) {
					const auto i = a_world.burning[n];
					if (a_world.file.lamps[i].world == a_world.here && cells.Has(a_world.file.lamps[i].at))
						a_world.close.push_back(n);
					else
						a_world.loaded[i] = false;
				}
			}
			if (!moved && frame % kLookEvery)
				return;
			uint32_t lit = 0, dark = 0;
			for (const auto n : a_world.close) {
				const auto i = a_world.burning[n];
				auto* thing = a_world.lampForms[i] ? RE::TESForm::LookupByID<RE::TESObjectREFR>(a_world.lampForms[i]) : nullptr;
				if (!thing) {
					a_world.loaded[i] = false;
					continue;
				}
				a_world.out[i] = thing->IsDisabled() || thing->IsDeleted();
				const auto* extra = thing->extraList.GetByType<RE::ExtraLight>();
				a_world.loaded[i] = !a_world.out[i] && extra && extra->lightData && extra->lightData->light;
				if (a_world.file.lamps[i].flags & kRoadLantern)
					++(a_world.out[i] ? dark : lit);
			}
			if (const bool was = roadsOut; lit != dark && (!lit || !dark)) {
				roadsOut = dark > 0;
				if (was != roadsOut) {
					all = true;
					logger::info("[Dovakarn far lamps] the road lanterns are {}", roadsOut ? "off, so their far light goes too" : "on");
				}
			}
		}

		bool IsOut(const World& a_world, uint32_t a_lamp)
		{
			return a_world.out[a_lamp] || (roadsOut && (a_world.file.lamps[a_lamp].flags & kRoadLantern));
		}

		LampLight LightNow(const World& a_world, uint32_t a_number, const RE::NiPoint3& a_eye, float a_seconds, float a_start, float a_end)
		{
			const auto i = a_world.burning[a_number];
			const auto& lamp = a_world.file.lamps[i];
			if (IsOut(a_world, i))
				return {};
			const float dx = lamp.at[0] - a_eye.x, dy = lamp.at[1] - a_eye.y, dz = lamp.at[2] - a_eye.z, square = dx * dx + dy * dy + dz * dz;
			float share = byDay;
			if (a_world.loaded[i])
				share *= 1 - NearShare(square, lamp.reach, a_start, a_end, lamp.flags & kNeverFades);
			if (share <= 0)
				return {};
			share *= Flicker(lamp, a_seconds, std::sqrt(square));
			constexpr float kWhite[3]{ 1, 1, 1 };
			float tint[3];
			std::copy_n(lamp.region == 0xFFFF ? kWhite : tints[lamp.region].data(), 3, tint);
			// By day it gives way to daylight as the lamps near by do (DayFire.h), as one that stands in the open
			const auto& look = globals::features::look;
			const float strength = std::max({ lamp.light[0] * tint[0], lamp.light[1] * tint[1], lamp.light[2] * tint[2] });
			const auto left = DovakarnLook::LampByDay(strength, lamp.reach, 1, look.Now().daylight, look.Numbers());
			return Shine(lamp, share, tint, left.strength, left.reach);
		}

		// The flames and lanterns, as the card draws them; which burn changes with the hour, so again now and then
		void FillPoints(World& a_world)
		{
			a_world.pointsFilled = std::max(frame, 1u);
			a_world.points.clear();
			for (const auto i : a_world.shown) {
				const auto& p = a_world.file.points[i];
				float burns = (p.flags & kRoadLantern) && roadsOut ? 0.0f : 1.0f, amount = 0.3f;
				if (p.lamp >= 0 && burns > 0) {
					const auto& lamp = a_world.file.lamps[p.lamp];
					amount = lamp.amount;
					if (IsOut(a_world, p.lamp))
						burns = 0;
					else if (lamp.region != 0xFFFF)
						burns = std::max({ tints[lamp.region][0], tints[lamp.region][1], tints[lamp.region][2] });
				}
				if (burns < 0.02f)
					continue;
				PointLight out{ { p.at[0], p.at[1], p.at[2] }, p.size, { p.colour[0] * burns, p.colour[1] * burns, p.colour[2] * burns } };
				out.full = p.world == a_world.here ? 7000.0f : 3000.0f;  // the game draws the flames of loaded cells itself; of another world's it draws none
				out.amount = amount;
				OwnTime(p.form, p.plugin, out.phase, out.beat);
				a_world.points.push_back(out);
			}
			a_world.pointCount = static_cast<uint32_t>(a_world.points.size());
			if (a_world.pointCount)
				Write(a_world.pointBuffer.get(), a_world.points);
		}

		// What the card is set to, and back again: the game keeps its own list of it and would not notice
		struct Kept
		{
			ID3D11DeviceContext* c = globals::d3d::context;
			ID3D11RenderTargetView* targets[D3D11_SIMULTANEOUS_RENDER_TARGET_COUNT]{};
			winrt::com_ptr<ID3D11DepthStencilView> depth;
			winrt::com_ptr<ID3D11BlendState> blend;
			float factor[4]{};
			UINT mask = 0, stencil = 0;
			winrt::com_ptr<ID3D11DepthStencilState> depthState;
			winrt::com_ptr<ID3D11RasterizerState> raster;
			winrt::com_ptr<ID3D11InputLayout> layout;
			D3D11_PRIMITIVE_TOPOLOGY topology{};
			winrt::com_ptr<ID3D11VertexShader> vs;
			winrt::com_ptr<ID3D11PixelShader> ps;
			winrt::com_ptr<ID3D11Buffer> first, frameNumbers;
			winrt::com_ptr<ID3D11ShaderResourceView> view;

			Kept()
			{
				c->OMGetRenderTargets(ARRAYSIZE(targets), targets, depth.put());
				c->OMGetBlendState(blend.put(), factor, &mask);
				c->OMGetDepthStencilState(depthState.put(), &stencil);
				c->RSGetState(raster.put());
				c->IAGetInputLayout(layout.put());
				c->IAGetPrimitiveTopology(&topology);
				c->VSGetShader(vs.put(), nullptr, nullptr);
				c->PSGetShader(ps.put(), nullptr, nullptr);
				c->VSGetConstantBuffers(0, 1, first.put());
				c->VSGetConstantBuffers(12, 1, frameNumbers.put());
				c->VSGetShaderResources(0, 1, view.put());
			}
			~Kept()
			{
				ID3D11Buffer* buffers[2]{ first.get(), frameNumbers.get() };
				ID3D11ShaderResourceView* views[1]{ view.get() };
				c->VSSetShaderResources(0, 1, views);
				c->VSSetConstantBuffers(0, 1, &buffers[0]);
				c->VSSetConstantBuffers(12, 1, &buffers[1]);
				c->VSSetShader(vs.get(), nullptr, 0);
				c->PSSetShader(ps.get(), nullptr, 0);
				c->IASetInputLayout(layout.get());
				c->IASetPrimitiveTopology(topology);
				c->RSSetState(raster.get());
				c->OMSetDepthStencilState(depthState.get(), stencil);
				c->OMSetBlendState(blend.get(), factor, mask);
				c->OMSetRenderTargets(ARRAYSIZE(targets), targets, depth.get());
				for (auto* target : targets)
					if (target)
						target->Release();
			}
			Kept(const Kept&) = delete;
			Kept& operator=(const Kept&) = delete;
		};

		void MakePointShaders()
		{
			if (shadersTried)
				return;
			shadersTried = true;
			pointVS.attach(static_cast<ID3D11VertexShader*>(Util::CompileShader(kPointShader, { { "VSHADER", "" } }, "vs_5_0")));
			pointPS.attach(static_cast<ID3D11PixelShader*>(Util::CompileShader(kPointShader, { { "PSHADER", "" } }, "ps_5_0")));
			if (!pointVS || !pointPS)
				logger::error("[Dovakarn far lamps] the points are off: their shader does not compile");
			if (adding)
				return;
			D3D11_BLEND_DESC blend{};
			blend.RenderTarget[0] = { TRUE, D3D11_BLEND_ONE, D3D11_BLEND_ONE, D3D11_BLEND_OP_ADD, D3D11_BLEND_ZERO, D3D11_BLEND_ONE, D3D11_BLEND_OP_ADD,
				D3D11_COLOR_WRITE_ENABLE_RED | D3D11_COLOR_WRITE_ENABLE_GREEN | D3D11_COLOR_WRITE_ENABLE_BLUE };
			D3D11_DEPTH_STENCIL_DESC depth{ .DepthEnable = TRUE, .DepthWriteMask = D3D11_DEPTH_WRITE_MASK_ZERO, .DepthFunc = D3D11_COMPARISON_LESS_EQUAL };
			D3D11_RASTERIZER_DESC raster{ .FillMode = D3D11_FILL_SOLID, .CullMode = D3D11_CULL_NONE, .DepthClipEnable = TRUE };
			auto* device = globals::d3d::device;
			DX::ThrowIfFailed(device->CreateBlendState(&blend, adding.put()));
			DX::ThrowIfFailed(device->CreateDepthStencilState(&depth, behind.put()));
			DX::ThrowIfFailed(device->CreateRasterizerState(&raster, bothSides.put()));
		}

		void DrawPoints()
		{
			drawPoints = false;  // once a frame
			MakePointShaders();
			if (!pointVS || !pointPS || !adding)
				return;
			auto* context = globals::d3d::context;
			D3D11_VIEWPORT port{};
			UINT ports = 1;
			context->RSGetViewports(&ports, &port);
			if (!ports || port.Height < 16)
				return;
			if (!world->pointsFilled || frame - world->pointsFilled >= kTurns)
				FillPoints(*world);
			if (!world->pointCount)
				return;

			const auto* sky = globals::game::sky;
			PointsCB numbers;
			numbers.strength = switches.points * (1 - DovakarnLook::Smooth(0, 0.6f, globals::features::look.Now().daylight));
			numbers.seconds = std::fmod(globals::state->timer, 3600.0f);
			numbers.dot = 2 / port.Height;
			if (sky && sky->fogFar > sky->fogNear) {
				numbers.fog[0] = sky->fogNear;
				numbers.fog[1] = 1 / (sky->fogFar - sky->fogNear);
				numbers.fog[2] = sky->fogPower;
				numbers.fog[3] = sky->fogClamp;
			}
			if (numbers.strength <= 0)
				return;
			if (!pointsCB)
				pointsCB = std::make_unique<ConstantBuffer>(ConstantBufferDesc<PointsCB>(), "DovakarnFarLamps::PointsCB");
			pointsCB->Update(numbers);

			globals::profiler->BeginPass("DovakarnFarLamps::Points");
			{
				Kept kept;
				ID3D11Buffer* first = pointsCB->CB();
				ID3D11Buffer* frameNumbers = *globals::game::perFrame;
				ID3D11ShaderResourceView* view = world->pointSRV.get();
				constexpr float kFactor[4]{ 1, 1, 1, 1 };
				context->OMSetRenderTargets(1, kept.targets, kept.depth.get());
				context->OMSetBlendState(adding.get(), kFactor, 0xFFFFFFFF);
				context->OMSetDepthStencilState(behind.get(), 0);
				context->RSSetState(bothSides.get());
				context->IASetInputLayout(nullptr);
				context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLESTRIP);
				context->VSSetConstantBuffers(0, 1, &first);
				context->VSSetConstantBuffers(12, 1, &frameNumbers);
				context->VSSetShaderResources(0, 1, &view);
				context->VSSetShader(pointVS.get(), nullptr, 0);
				context->PSSetShader(pointPS.get(), nullptr, 0);
				context->DrawInstanced(4, world->pointCount, 0, 0);
			}
			globals::profiler->EndPass();
		}

		struct RenderEffects
		{
			static void thunk(void* a_accumulator, uint32_t a_flags)
			{
				func(a_accumulator, a_flags);
				if (drawPoints && globals::game::shadowState->GetRuntimeData().renderTargets[0] == RE::RENDER_TARGETS::kMAIN)
					DrawPoints();
			}
			static inline REL::Relocation<decltype(thunk)> func;
		};
	}

	void Tick()
	{
		++frame;
		if (seenRereads != DovakarnShadows::rereads) {
			const bool first = seenRereads == ~0u;
			seenRereads = DovakarnShadows::rereads;
			if (first) {
				filesThere = true;
				for (const auto* file : kFiles) {
					std::error_code ec;
					if (!std::filesystem::exists(file, ec)) {
						logger::info("[Dovakarn far lamps] off: {} is not there", std::filesystem::path(file).string());
						filesThere = false;
					}
				}
			}
			const auto read = Read();
			if (first || !(read == switches)) {
				switches = read;
				none.clear();
				logger::info("[Dovakarn far lamps] FarLamps={} FarLampPoints={}", switches.lamps, switches.points);
			}
		}

		active = drawPoints = false;
		night = 0;
		if (!filesThere || (switches.lamps <= 0 && switches.points <= 0)) {
			if (world && !loading)
				world.reset();
			return;
		}

		{
			std::lock_guard guard(lock);
			if (arrived) {
				if (arrived->lightBuffer) {
					world = std::move(arrived);
					NameLamps(*world);
					cells = {};
					all = true;
				} else {
					none.insert(arrived->name);
				}
				arrived.reset();
			}
		}

		SeeHour();
		if (switches.lamps <= 0)
			night = 0;
		const auto [here, land] = WorldNames();
		if (here.empty()) {
			night = 0;
			return;
		}
		if (!world || world->name != here) {
			if (!none.contains(here) && !loading.exchange(true))
				std::thread(Load, here, land).detach();
			return;
		}
		tints.resize(world->file.regions.size());
		for (size_t i = 0; i < tints.size(); ++i) {
			float tint[3];
			ByHour(world->file.regions[i], hour, tint);
			tints[i] = { tint[0], tint[1], tint[2] };
		}
		SeeLoaded(*world);
		const bool inMap = globals::state->isMapMenuOpen;
		active = switches.lamps > 0 && byDay > 0 && !inMap;
		drawPoints = switches.points > 0 && world->pointBuffer && !inMap && !globals::state->IsMainOrLoadingMenuOpen() && globals::features::look.Now().daylight < 0.6f;
	}

	bool Active() { return active; }
	float Night() { return night; }

	void Bind()
	{
		ZoneScoped;
		auto* context = globals::d3d::context;
		if (!lampsCB)
			lampsCB = std::make_unique<ConstantBuffer>(ConstantBufferDesc<LampsCB>(), "DovakarnFarLamps::LampsCB");
		LampsCB numbers;
		numbers.night = night;
		if (active) {
			// As they are the two numbers the game itself fades its lamps by (SkyrimSE 1.6.1170, 0x141508eb0)
			static const float& start = *reinterpret_cast<float*>(REL::RelocationID(527668, 414582).address());
			static const float& end = *reinterpret_cast<float*>(REL::RelocationID(527669, 414583).address());
			auto& w = *world;
			const auto eye = Util::GetEyePosition();
			const float seconds = std::fmod(globals::state->timer, 3600.0f);
			if (w.livelyAt.GetSquaredDistance(eye) > 1000.0f * 1000.0f) {
				all |= w.livelyAt.GetSquaredDistance(eye) > 8000.0f * 8000.0f;
				w.livelyAt = eye;
				w.lively.clear();
				for (uint32_t n = 0; n < w.burning.size(); ++n) {
					const auto& lamp = w.file.lamps[w.burning[n]];
					const float dx = lamp.at[0] - eye.x, dy = lamp.at[1] - eye.y;
					if (dx * dx + dy * dy < kLively * kLively)
						w.lively.push_back(n);
				}
			}
			if (all) {
				for (uint32_t n = 0; n < w.burning.size(); ++n)
					w.lights[n] = LightNow(w, n, eye, seconds, start, end);
			} else {
				for (uint32_t n = frame % kTurns; n < w.burning.size(); n += kTurns)
					w.lights[n] = LightNow(w, n, eye, seconds, start, end);
				for (const auto n : w.lively)
					w.lights[n] = LightNow(w, n, eye, seconds, start, end);
			}
			all = false;
			Write(w.lightBuffer.get(), w.lights);
			numbers.origin[0] = w.grid.origin[0];
			numbers.origin[1] = w.grid.origin[1];
			numbers.size[0] = w.grid.width;
			numbers.size[1] = w.grid.height;
			ID3D11ShaderResourceView* views[4]{ w.squaresSRV.get(), w.listSRV.get(), w.placesSRV.get(), w.lightSRV.get() };
			context->CSSetShaderResources(23, 4, views);
		}
		lampsCB->Update(numbers);
		ID3D11Buffer* buffer = lampsCB->CB();
		context->CSSetConstantBuffers(8, 1, &buffer);
	}

	void Unbind()
	{
		auto* context = globals::d3d::context;
		ID3D11ShaderResourceView* views[4]{};
		ID3D11Buffer* buffer = nullptr;
		context->CSSetShaderResources(23, 4, views);
		context->CSSetConstantBuffers(8, 1, &buffer);
	}

	void Install()
	{
		stl::detour_thunk<RenderEffects>(REL::RelocationID(99940, 106585));
	}

	void ClearShaderCache()
	{
		pointVS = nullptr;
		pointPS = nullptr;
		shadersTried = false;
	}
}
