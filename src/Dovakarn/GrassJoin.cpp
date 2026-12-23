#include "Dovakarn/GrassJoin.h"

// Dovakarn fork of Community Shaders (GPL-3.0): see GrassJoin.h for what this is, whose idea it follows and its switches.
//
// The game's side, as read in SkyrimSE 1.6.1170 (addresses there; checked again before anything is hooked):
//   0x140E1E480  the shape's OnVisible: every group's box against the view, the group's `visible` set, the shape listed if any is
//   0x1414F2AD0  draws one render pass; geometry type 10, grass only: a DrawIndexedInstanced for every visible group, its number
//                in vertex constant buffer 7 (by which the shader finds the group in the table of fades, buffer 8)
//   0x140E1E2E0  RemoveGroup, 0x140E1EDC0 the shape's end: the only two places that let a group go
// A group is filled when it is made and never changes. Its buffer keeps a copy of the tufts in main memory, from which the card's
// buffer is made again when grass goes back to being drawn by the game.

#include "Dovakarn/GrassJoinStore.h"
#include "Dovakarn/GrassJoinWait.h"
#include "DovakarnShadows.h"
#include "Globals.h"
#include "ShaderCache.h"
#include "State.h"

#include <mutex>

namespace DovakarnGrassJoin
{
	namespace
	{
		using namespace Rules;

		constexpr uint32_t kWaitFrames = 60;  // so long after it was switched on nothing is joined yet

		constexpr const wchar_t* kFiles[] = { L"Data/Shaders/RunGrassJoin.hlsl", L"Data/Shaders/GrassJoin/GrassJoin.hlsli" };

		// ---- the game's things ----

		struct GameBuffer
		{
			ID3D11Buffer* card;
			const void* copy;
			uint32_t bytes;
		};

		struct Group  // BSMultiStreamInstanceTriShape::InstanceGroup, a BSMultiBoundAABB
		{
			std::byte pad00[0x1C];
			float centre[3];
			std::uint32_t pad28;
			float half[3];
			std::uint32_t pad38[2];
			GameBuffer* tufts;
			std::uint32_t pad48;
			std::uint32_t count;
			bool visible;
		};
		static_assert(offsetof(Group, centre) == 0x1C && offsetof(Group, half) == 0x2C && offsetof(Group, tufts) == 0x40 &&
					  offsetof(Group, count) == 0x4C && offsetof(Group, visible) == 0x50);

		using GameShape = RE::BSMultiStreamInstanceTriShape;

		std::span<Group* const> GroupsOf(GameShape* a_shape)
		{
			const auto& list = a_shape->GetMultiStreamTrishapeRuntimeData().unk160;
			return { reinterpret_cast<Group* const*>(list.data()), list.size() };
		}

		// The constants of the grass shader's vertex buffer 2, as the game fills them for the draw at hand
		struct GeometryConstants
		{
			float worldViewProj[4][4];
			float worldView[4][4];
			float world[4][4];
			float previousWorld[4][4];
			float fogNearColor[4];
			float windVector[4];
			float dirLightDirection[3], previousWindTimer;
			float dirLightColor[3], fadeStart;
			float ambientColor[3], fadeRange;
			float scaleMask[3], shadowClamp;
		};
		static_assert(sizeof(GeometryConstants) == 0x160);

		// ---- what we know of them ----

		struct Piece  // a group
		{
			Group* group = nullptr;
			uint32_t firstRun = 0;
			uint32_t runs = 0;  // 0: not in the store
			uint32_t tufts = 0;
			bool never = false;  // unlike what we know: the game draws it
		};

		struct Bundle  // a type's mesh, 32 times over. Every shape of the type has the same one
		{
			Mesh mesh;
			winrt::com_ptr<ID3D11Buffer> corners, indices;  // the game's, on their way to where they can be read
			bool never = false;
		};

		struct Sight  // what decides which tufts are drawn
		{
			Fade fade;
			Thin thin;
		};

		struct Shape
		{
			std::vector<Piece> pieces;  // by the group's number
			Boxes boxes;
			std::vector<uint16_t> inView;
			uint32_t kind = 0;      // tells grass types apart, the same every time the game is played
			uint32_t stored = 0;    // pieces in the store
			uint32_t views = 1;     // how often it was looked at
			uint32_t listed = 0;    // the look `runs` was made for
			Sight sight{};          // and from where, and how far grass is seen
			std::vector<uint32_t> runs;
			Store::Place place;     // of `runs` in the list on the card
			std::shared_ptr<Bundle> bundle;
			const void* bundleOf = nullptr;
			uint32_t left = 0;      // pieces in view the game draws
			uint32_t joined = 0, gone = 0, tufts = 0, thinned = 0;
			Patience patience;      // for its shaders
			uint32_t without = 0;   // draws they were not there for
			bool never = false;
			bool crowded = false;   // more pieces than the game's table of fades, for now
		};

		struct Switches
		{
			bool enabled = false;
			uint32_t mostRuns = 512 * 1024;
			uint32_t copiesAFrame = 192;
			bool dropFaded = true;
			bool bundles = true;
			float thinFrom = 6000, thinLeast = 0.25f, thinWider = 0.75f;
			bool log = false;
		} switches;

		std::atomic<bool> on{ false };
		bool available = false, hooked = false;
		uint32_t seenRereads = 0;

		std::mutex lock;  // everything below; the game frees shapes and groups on threads of its own
		std::unordered_map<const void*, std::unique_ptr<Shape>> shapes;
		std::unordered_map<const void*, std::weak_ptr<Bundle>> bundles;  // by the game's mesh, which lives as long as a shape of it
		Store store;
		uint32_t frame = kWaitFrames, readyFrom = kWaitFrames * 2, copies = 0, wideFrames = 0;
		std::unordered_set<std::string> said;

		struct Sums
		{
			uint32_t frames = 0;
			uint64_t shapes = 0, bundled = 0, joined = 0, tufts = 0, thinned = 0, left = 0, gone = 0, copies = 0, waiting = 0;
			int64_t look = 0, draw = 0, now = 0, worst = 0, since = 0;
			uint32_t returns = 0, crowded = 0;
			std::unordered_set<const void*> seen;
		} sums;

		int64_t Now()
		{
			LARGE_INTEGER now;
			QueryPerformanceCounter(&now);
			return now.QuadPart;
		}

		void SayOnce(std::string a_text)
		{
			if (said.size() < 64 && said.insert(a_text).second)
				logger::warn("[Dovakarn grass] {}", a_text);
		}

		std::string NameOf(const GameShape* a_shape)
		{
			const char* name = a_shape->name.c_str();
			return name && *name ? name : "a type without a name";
		}

		// Another number for every grass type, the same one in every game
		uint32_t KindOf(const GameShape* a_shape)
		{
			uint32_t hash = 2166136261u;
			for (const char* c = a_shape->name.c_str(); c && *c; ++c)
				hash = (hash ^ static_cast<uint8_t>(*c)) * 16777619u;
			return hash;
		}

		// ---- the game's functions ----

		// BSGeometry::OnVisible: hands a shape in view to the pass lists
		void ListShape(GameShape* a_shape, RE::NiCullingProcess& a_process, std::int32_t a_alphaGroup)
		{
			static REL::Relocation<void(GameShape*, RE::NiCullingProcess&, std::int32_t)> func{ REL::ID(70926) };
			func(a_shape, a_process, a_alphaGroup);
		}

		// The one place the game draws instances from: sets the layout, brings its states up to date, binds the mesh and draws
		void DrawInstances(const void* a_mesh, uint32_t a_triangles, uint32_t a_instances, uint64_t a_vertexDesc, const GameBuffer& a_buffer)
		{
			static REL::Relocation<void(void*, const void*, uint32_t, uint32_t, uint32_t, uint64_t, const GameBuffer*)> func{ REL::ID(77265) };
			func(globals::game::renderer, a_mesh, 0, a_triangles, a_instances, a_vertexDesc, &a_buffer);
		}

		// The shape's mesh 32 times over, or nothing as long as it is not there: read back from the card, which takes a few frames
		const Mesh* BundleOf(Shape& a_known, GameShape* a_shape)
		{
			const auto& geometry = a_shape->GetGeometryRuntimeData();
			const auto* game = reinterpret_cast<ID3D11Buffer* const*>(geometry.rendererData);  // corners, indices
			if (!switches.bundles || !game)
				return nullptr;
			if (a_known.bundleOf != game) {
				if (bundles.size() > 256)
					std::erase_if(bundles, [](const auto& a_entry) { return a_entry.second.expired(); });
				auto& entry = bundles[game];
				a_known.bundle = entry.lock();
				if (!a_known.bundle)
					entry = a_known.bundle = std::make_shared<Bundle>();
				a_known.bundleOf = game;
			}
			Bundle& bundle = *a_known.bundle;
			if (bundle.mesh.Corners() || bundle.never)
				return bundle.never ? nullptr : &bundle.mesh;
			auto* context = globals::d3d::context;
			const auto stride = static_cast<uint32_t>(*reinterpret_cast<const uint64_t*>(&geometry.vertexDesc) & 0xF) * 4;
			const uint32_t corners = a_shape->GetTrishapeRuntimeData().vertexCount, indices = a_shape->GetTrishapeRuntimeData().triangleCount * 3u;
			const auto fail = [&](const char* a_why) {
				SayOnce(std::format("{} {}: drawn tuft by tuft", NameOf(a_shape), a_why));
				bundle.never = true;
				bundle.corners = bundle.indices = nullptr;
				return nullptr;
			};
			if (!bundle.corners) {
				if (!game[0] || !game[1] || !corners || !indices || corners > Mesh::kMostCorners)
					return fail("has a mesh too big to be bundled");
				const auto fetch = [&](ID3D11Buffer* a_from, uint32_t a_bytes, winrt::com_ptr<ID3D11Buffer>& a_to) {
					D3D11_BUFFER_DESC desc{};
					a_from->GetDesc(&desc);
					if (desc.ByteWidth < a_bytes)
						return false;
					desc = { desc.ByteWidth, D3D11_USAGE_STAGING, 0, D3D11_CPU_ACCESS_READ, 0, 0 };
					if (FAILED(globals::d3d::device->CreateBuffer(&desc, nullptr, a_to.put())))
						return false;
					context->CopyResource(a_to.get(), a_from);
					return true;
				};
				if (!fetch(game[0], corners * stride, bundle.corners) || !fetch(game[1], indices * 2, bundle.indices))
					return fail("has a mesh that cannot be read");
				return nullptr;
			}
			D3D11_MAPPED_SUBRESOURCE from{}, order{};
			const HRESULT first = context->Map(bundle.corners.get(), 0, D3D11_MAP_READ, D3D11_MAP_FLAG_DO_NOT_WAIT, &from);
			if (first == DXGI_ERROR_WAS_STILL_DRAWING)
				return nullptr;
			if (FAILED(first))
				return fail("has a mesh that cannot be read");
			const HRESULT second = context->Map(bundle.indices.get(), 0, D3D11_MAP_READ, D3D11_MAP_FLAG_DO_NOT_WAIT, &order);
			bool made = false;
			if (SUCCEEDED(second)) {
				made = bundle.mesh.Make(globals::d3d::device, from.pData, stride, corners, static_cast<const uint16_t*>(order.pData), indices);
				context->Unmap(bundle.indices.get(), 0);
			}
			context->Unmap(bundle.corners.get(), 0);
			if (second == DXGI_ERROR_WAS_STILL_DRAWING)
				return nullptr;
			if (!made)
				return fail("has a mesh that cannot be bundled");
			bundle.corners = bundle.indices = nullptr;
			return &bundle.mesh;
		}

		// ---- in and out of the store ----

		bool HasRoom()
		{
			switch (store.Refused()) {
			case Store::Trouble::Full:
				SayOnce(std::format("the store is full at {} MB (MostMB): the game draws the rest itself", store.Size() / 1024));
				return false;
			case Store::Trouble::NoRoom:
				SayOnce(std::format("the card has no room for more than {} MB of it: the game draws the rest itself", store.Size() / 1024));
				return false;
			default:
				return true;
			}
		}

		// Copies a group's tufts into the store and lets the game's buffer of them on the card go. Render thread.
		void PutIn(Shape& a_shape, Piece& a_piece)
		{
			Group& group = *a_piece.group;
			GameBuffer* buffer = group.tufts;
			if (!group.count || !buffer || !buffer->copy || buffer->bytes != group.count * kTuftBytes) {
				a_piece.never = true;
				return;
			}
			if (!buffer->card)
				return;
			const auto start = store.Put(buffer->copy, group.count, a_shape.kind);
			if (!start)
				return;
			buffer->card->Release();
			buffer->card = nullptr;
			group.visible = false;  // the game's own draw passes it by
			a_piece.firstRun = *start;
			a_piece.runs = RunsFor(group.count);
			a_piece.tufts = group.count;
			++a_shape.stored;
			++sums.copies;
		}

		// Out of the store. a_kept: the group lives on, the game's buffer is made again from the copy in main memory
		void TakeOut(Shape& a_shape, Piece& a_piece, bool a_kept)
		{
			if (!a_piece.runs)
				return;
			store.Give(a_piece.firstRun, a_piece.runs);
			a_piece.runs = 0;
			--a_shape.stored;
			if (!a_kept)
				return;
			GameBuffer* buffer = a_piece.group->tufts;
			if (buffer && !buffer->card && buffer->copy) {
				// As the game makes it (0x140E47EF0)
				const D3D11_BUFFER_DESC desc{ buffer->bytes, D3D11_USAGE_DEFAULT, D3D11_BIND_VERTEX_BUFFER, 0, 0, 0 };
				const D3D11_SUBRESOURCE_DATA data{ buffer->copy, 0, 0 };
				if (FAILED(globals::d3d::device->CreateBuffer(&desc, &data, &buffer->card)))
					SayOnce("a buffer of the game's could not be made again: a piece of grass is missing");
			}
		}

		// Hands the whole shape back to the game's own drawing, the groups in view marked as the game would have
		void Return(Shape& a_shape)
		{
			if (!a_shape.stored)
				return;
			for (auto& piece : a_shape.pieces)
				if (piece.group)
					TakeOut(a_shape, piece, true);
			for (const auto index : a_shape.inView)
				if (index < a_shape.pieces.size() && a_shape.pieces[index].group)
					a_shape.pieces[index].group->visible = true;
			a_shape.listed = 0;
			++sums.returns;
		}

		// ---- in view ----

		// What is new or gone among the shape's groups
		void Follow(Shape& a_known, std::span<Group* const> a_groups)
		{
			if (a_known.pieces.size() != a_groups.size()) {
				for (std::size_t i = a_groups.size(); i < a_known.pieces.size(); ++i)
					TakeOut(a_known, a_known.pieces[i], false);
				a_known.pieces.resize(a_groups.size());
				a_known.boxes.Resize(static_cast<uint32_t>(a_groups.size()));
			}
			for (uint32_t i = 0; i < a_groups.size(); ++i) {
				Piece& piece = a_known.pieces[i];
				if (piece.group == a_groups[i])
					continue;
				TakeOut(a_known, piece, false);
				piece = {};
				piece.group = a_groups[i];
				if (piece.group)
					a_known.boxes.Set(i, piece.group->centre, piece.group->half);
				else
					a_known.boxes.Forget(i);
			}
		}

		// Unlike anything we know of grass: the game keeps drawing it
		const char* Unfit(GameShape* a_shape)
		{
			const auto& geometry = a_shape->GetGeometryRuntimeData();
			const auto* property = geometry.shaderProperty.get();
			static REL::Relocation<const RE::NiRTTI*> grass{ RE::BSGrassShaderProperty::Ni_RTTI };
			if (!property || property->GetRTTI() != grass.get())
				return "is not drawn as grass";
			if ((*reinterpret_cast<const uint64_t*>(&geometry.vertexDesc) >> 2 & 0x3C) != kTuftBytes)
				return "keeps its tufts another way";
			return nullptr;
		}

		struct Shape_OnVisible
		{
			static void thunk(GameShape* a_shape, RE::NiCullingProcess& a_process, std::int32_t a_alphaGroup)
			{
				if (!on.load(std::memory_order_relaxed)) {
					func(a_shape, a_process, a_alphaGroup);
					return;
				}
				const int64_t start = switches.log ? Now() : 0;
				bool any = false;
				{
					std::unique_lock guard(lock);
					auto& known = shapes[a_shape];
					if (!known) {
						known = std::make_unique<Shape>();
						known->kind = KindOf(a_shape);
						known->patience.Seen(frame);
					}
					const auto groups = GroupsOf(a_shape);
					if (!known->never) {
						if (const char* why = Unfit(a_shape)) {
							SayOnce(std::format("{} {}: drawn by the game", NameOf(a_shape), why));
							Return(*known);
							known->never = true;
						}
					}
					// Between two places, with the old one's pieces still there: only for as long as it lasts
					known->crowded = !known->never && groups.size() > kMostGroups;
					if (known->crowded) {
						++sums.crowded;
						if (known->stored)
							Return(*known);
						SayOnce(std::format("{} has more pieces than the game's table of fades: drawn by the game until they are fewer", NameOf(a_shape)));
					}
					if (known->never || known->crowded) {
						guard.unlock();
						func(a_shape, a_process, a_alphaGroup);
						return;
					}
					Follow(*known, groups);

					// The view's planes; the far one stands at the end of the grass, as in the game's own code
					float planes[6][4];
					for (int p = 0; p < 6; ++p) {
						const auto& plane = a_process.planes.cullingPlanes[p];
						planes[p][0] = plane.normal.x, planes[p][1] = plane.normal.y, planes[p][2] = plane.normal.z, planes[p][3] = plane.constant;
					}
					if (const float end = a_shape->GetMultiStreamTrishapeRuntimeData().renderDistance; end != 0 && a_process.camera) {
						const auto& camera = a_process.camera->world;
						const RE::NiPoint3 ahead{ camera.rotate.entry[0][0], camera.rotate.entry[1][0], camera.rotate.entry[2][0] };
						const RE::NiPoint3 at = camera.translate + ahead * end;
						planes[1][0] = -ahead.x, planes[1][1] = -ahead.y, planes[1][2] = -ahead.z;
						planes[1][3] = -(ahead.x * at.x + ahead.y * at.y + ahead.z * at.z);
					}
					auto& inView = known->inView;
					inView.clear();
					known->boxes.InView(planes, a_process.planes.activePlanes.underlying(), inView);
					std::erase_if(inView, [&](uint16_t a_index) { return !known->pieces[a_index].group; });
					if (known->stored < known->pieces.size()) {
						// The ones still the game's to draw
						for (auto& piece : known->pieces)
							if (piece.group && !piece.runs)
								piece.group->visible = false;
						for (const auto index : inView)
							if (!known->pieces[index].runs)
								known->pieces[index].group->visible = true;
					}
					++known->views;
					any = !inView.empty();
					if (start) {
						const int64_t took = Now() - start;
						sums.look += took;
						sums.now += took;
					}
				}
				if (any)
					ListShape(a_shape, a_process, a_alphaGroup);
			}
			static inline REL::Relocation<decltype(thunk)> func;
		};

		// ---- drawn ----

		struct Shaders
		{
			ID3D11VertexShader* plain = nullptr;
			ID3D11VertexShader* joined = nullptr;
			const char* missing = nullptr;  // in words, for the log
		};

		// The vertex shader bound now and its twin, or nothing while they are not both there: the game's own shader is bound (effects
		// off, still compiling), or something other than the grass shader draws this
		Shaders FindShaders()
		{
			auto* state = globals::state;
			auto* cache = globals::shaderCache;
			const auto* shader = state->currentShader;
			if (!shader || shader->shaderType.get() != RE::BSShader::Type::Grass || !cache->IsEnabled())
				return { .missing = "drawn by another kind of shader, or with the effects off" };
			const auto* plain = cache->GetVertexShader(*shader, state->modifiedVertexDescriptor);
			if (!plain || !plain->shader)
				return { .missing = "our own shader for it is not there" };
			Shaders found;
			found.plain = reinterpret_cast<ID3D11VertexShader*>(plain->shader);
			winrt::com_ptr<ID3D11VertexShader> bound;
			globals::d3d::context->VSGetShader(bound.put(), nullptr, nullptr);
			if (bound.get() != found.plain)
				return { .missing = "another shader is bound than ours" };
			const auto* joined = cache->GetVertexShader(*shader, state->modifiedVertexDescriptor | kJoined);
			if (!joined || !joined->shader)
				return { .missing = "its joined shader is not there" };
			found.joined = reinterpret_cast<ID3D11VertexShader*>(joined->shader);
			return found;
		}

		// From where, and how far, grass is seen in the draw at hand
		Sight SightNow(const GameShape* a_shape)
		{
			Sight sight{};
			static REL::Relocation<const GeometryConstants*> constants{ REL::ID(414756) };
			const auto& state = globals::game::shadowState->GetRuntimeData();
			const auto& world = a_shape->world;
			// (the boxes are in the world's own units, the tufts in the shape's: the same thing, unless somebody moves it)
			const bool still = world.scale == 1 && world.translate == RE::NiPoint3{} && world.rotate.entry[0][0] == 1 && world.rotate.entry[1][1] == 1 && world.rotate.entry[2][2] == 1;
			if (!still)
				return sight;
			if (switches.dropFaded && state.alphaTestEnabled) {
				std::memcpy(sight.fade.clip, constants->worldViewProj, sizeof(sight.fade.clip));
				sight.fade.start = constants->fadeStart;
				sight.fade.range = constants->fadeRange;
				sight.fade.cut = state.alphaTestRef;
			}
			// (the matrix takes the world to the camera, which only moves it)
			for (int axis = 0; axis < 3; ++axis)
				sight.thin.eye[axis] = -constants->world[axis][3];
			sight.thin.from = switches.thinFrom;
			sight.thin.least = switches.thinLeast;
			return sight;
		}

		// What of the shape is drawn until it is looked at again, or from elsewhere
		void MakeList(Shape& a_known, GameShape* a_shape, const Sight& a_sight, bool a_mayStore)
		{
			const auto groups = GroupsOf(a_shape);
			// Near ones first: what stands behind them is then not worked out dot by dot
			static std::vector<std::pair<float, uint16_t>> order;  // render thread, under the lock
			order.clear();
			for (const auto index : a_known.inView)
				if (index < groups.size() && a_known.pieces[index].group && groups[index] == a_known.pieces[index].group)
					order.emplace_back(a_sight.thin.Nearest(groups[index]->centre, groups[index]->half), index);
			std::ranges::sort(order);
			a_mayStore = a_mayStore && a_known.stored < a_known.pieces.size() && HasRoom();
			a_known.runs.clear();
			a_known.left = a_known.joined = a_known.gone = a_known.tufts = a_known.thinned = 0;
			for (const auto& [nearest, index] : order) {
				Piece& piece = a_known.pieces[index];
				if (a_sight.fade.Gone(piece.group->centre, piece.group->half)) {
					++a_known.gone;
					if (!piece.runs)
						piece.group->visible = false;
					continue;
				}
				if (!piece.runs && !piece.never && a_mayStore && copies) {
					--copies;
					PutIn(a_known, piece);
				}
				if (!piece.runs) {
					piece.group->visible = true;
					++a_known.left;
					continue;
				}
				const uint32_t drawn = a_sight.thin.Drawn(nearest, piece.tufts), runs = std::min(RunsFor(drawn), piece.runs);
				++a_known.joined;
				a_known.tufts += std::min(runs * kTuftsInRun, piece.tufts);
				a_known.thinned += piece.tufts - std::min(runs * kTuftsInRun, piece.tufts);
				for (uint32_t i = 0; i < runs; ++i)
					a_known.runs.push_back(PackRun(piece.firstRun + i, index));
			}
			// With copies to spare, the ones behind the camera: turning round then finds them there
			if (a_mayStore) {
				for (uint32_t i = 0; i < a_known.pieces.size() && copies; ++i) {
					Piece& piece = a_known.pieces[i];
					if (piece.runs || piece.never || !piece.group || i >= groups.size() || groups[i] != piece.group || piece.group->visible)
						continue;
					--copies;
					PutIn(a_known, piece);
				}
			}
			a_known.listed = a_known.views;
			a_known.sight = a_sight;
			a_known.place = {};
		}

		// Called where the game is about to go through a grass shape's groups. True: all of it is drawn, it need not
		bool DrawShape(GameShape* a_shape)
		{
			if (!on.load(std::memory_order_relaxed))
				return false;
			const int64_t start = switches.log ? Now() : 0;
			Shaders shaders;
			uint32_t runs = 0, left = 0;
			const Mesh* bundle = nullptr;
			{
				std::lock_guard guard(lock);
				const auto it = shapes.find(a_shape);
				if (it == shapes.end() || it->second->never || it->second->crowded)
					return false;
				Shape& known = *it->second;
				shaders = FindShaders();
				if (shaders.joined && !store.Open(globals::d3d::device, globals::d3d::context)) {
					SayOnce("its buffers could not be made: the game draws all grass itself");
					return false;
				}
				if (!shaders.joined) {
					if (known.stored) {
						// Drawn by something else, or our shaders were dropped. Should it go on, it is tried less and less often
						const auto* by = globals::state->currentShader;
						SayOnce(std::format("handed back to the game for a while: drawn {} (shader type {}, {:X})",
							globals::shaderCache->IsEnabled() ? "without our grass shader" : "with the effects off",
							by ? static_cast<uint32_t>(by->shaderType.get()) : 0u, globals::state->modifiedVertexDescriptor));
						Return(known);
						known.patience.HandedBack(frame);
					}
					// Only this type waits: one whose shader never came once kept all others from being joined (Lake Ilinalta, 23/12/2026)
					known.patience.Missing(frame);
					if (++known.without == 1200)
						SayOnce(std::format("{} is still drawn by the game: {} ({:X})", NameOf(a_shape), shaders.missing, globals::state->modifiedVertexDescriptor));
					sums.waiting += known.inView.size();
					return false;
				}
				// (stored only at the first draw after a look: depth and colour of a piece then always go the same way)
				const bool looked = known.listed != known.views;
				if (const Sight sight = SightNow(a_shape); looked || std::memcmp(&sight, &known.sight, sizeof(sight)))
					MakeList(known, a_shape, sight, looked && frame >= readyFrom && known.patience.Over(frame));
				bundle = known.runs.empty() ? nullptr : BundleOf(known, a_shape);
				if (!known.runs.empty() && !(store.List(known.runs, known.place) && store.Bind(known.place, bundle ? bundle->Corners() : 0, switches.thinFrom, switches.thinLeast, switches.thinWider))) {
					SayOnce("what to draw could not be written for the card: drawn by the game");
					Return(known);
					return false;
				}
				runs = static_cast<uint32_t>(known.runs.size());
				left = known.left;
				if (start) {
					sums.shapes += runs != 0;
					sums.bundled += bundle != nullptr;
					sums.joined += known.joined;
					sums.tufts += known.tufts;
					sums.thinned += known.thinned;
					sums.left += left;
					sums.gone += known.gone;
					sums.seen.insert(a_shape);
				}
			}
			if (runs) {
				auto* context = globals::d3d::context;
				context->VSSetShader(shaders.joined, nullptr, 0);
				const auto& geometry = a_shape->GetGeometryRuntimeData();
				const GameBuffer none{ store.Nothing(), nullptr, 0 };
				const uint32_t triangles = a_shape->GetTrishapeRuntimeData().triangleCount;
				const auto desc = *reinterpret_cast<const uint64_t*>(&geometry.vertexDesc);
				if (bundle) {
					// (the shape keeps it: render thread, and only this thread's Take lets shapes go while they are drawn)
					const void* mesh[6]{ bundle->Vertices(), bundle->Indices() };  // as RE::BSGraphics::TriShape begins
					DrawInstances(mesh, triangles * kTuftsInRun, runs, desc, none);
				} else {
					DrawInstances(geometry.rendererData, triangles, runs * kTuftsInRun, desc, none);
				}
				context->VSSetShader(shaders.plain, nullptr, 0);
			}
			if (start) {
				const int64_t took = Now() - start;
				std::lock_guard guard(lock);
				sums.draw += took;
				sums.now += took;
			}
			return left == 0;
		}

		// ---- let go ----

		struct Shape_RemoveGroup
		{
			static void thunk(GameShape* a_shape, std::uint32_t a_index)
			{
				// The lock is kept while the game lets the group go: Store lets a part of it go too. (The game's own lock in there
				// is never held by anything that comes here: it would wait for itself.)
				std::lock_guard guard(lock);
				if (const auto it = shapes.find(a_shape); it != shapes.end() && a_index < it->second->pieces.size()) {
					Shape& known = *it->second;
					TakeOut(known, known.pieces[a_index], false);
					known.pieces[a_index] = {};
					known.boxes.Forget(a_index);
					std::erase(known.inView, static_cast<uint16_t>(a_index));
					known.listed = 0;
				}
				func(a_shape, a_index);
			}
			static inline REL::Relocation<decltype(thunk)> func;
		};

		struct Shape_End
		{
			static void* thunk(GameShape* a_shape, std::uint32_t a_flags)
			{
				{
					std::lock_guard guard(lock);
					if (const auto it = shapes.find(a_shape); it != shapes.end()) {
						for (auto& piece : it->second->pieces)
							TakeOut(*it->second, piece, false);
						shapes.erase(it);
					}
				}
				return func(a_shape, a_flags);
			}
			static inline REL::Relocation<decltype(thunk)> func;
		};

		// ---- switches ----

		// Skyrim's drawing of grass groups begins with `mov r13d, [r14+170h]`, r14 the shape. In its place: DrawShape first, and past
		// all of it when that says so
		bool HookDraw()
		{
			constexpr std::size_t kFrom = 0x648, kTo = 0x73A;
			constexpr std::uint8_t kLoad[]{ 0x45, 0x8B, 0xAE, 0x70, 0x01, 0x00, 0x00 };  // mov r13d, [r14+170h]
			constexpr std::uint8_t kNext[]{ 0x33, 0xFF };                              // xor edi, edi
			constexpr std::uint8_t kEnd[]{ 0x4C, 0x8B, 0x6C, 0x24, 0x48 };             // mov r13, [rsp+48h]
			const std::uintptr_t function = REL::ID(107637).address();
			const std::uintptr_t from = function + kFrom, to = function + kTo;
			if (std::memcmp(reinterpret_cast<const void*>(from), kLoad, sizeof(kLoad)) || std::memcmp(reinterpret_cast<const void*>(from + sizeof(kLoad)), kNext, sizeof(kNext)) ||
				std::memcmp(reinterpret_cast<const void*>(to), kEnd, sizeof(kEnd)))
				return false;

			struct Code : Xbyak::CodeGenerator
			{
				Code(std::uintptr_t a_draw, std::uintptr_t a_next, std::uintptr_t a_end)
				{
					Xbyak::Label done;
					// The function's own room for calls lies at the bottom of its stack, 16 aligned: nothing to set up
					mov(rcx, r14);
					mov(rax, a_draw);
					call(rax);
					test(al, al);
					mov(r13d, ptr[r14 + 0x170]);
					jnz(done);
					jmp(ptr[rip]);
					dq(a_next);
					L(done);
					jmp(ptr[rip]);
					dq(a_end);
				}
			};
			Code code(reinterpret_cast<std::uintptr_t>(&DrawShape), from + sizeof(kLoad), to);
			auto& trampoline = SKSE::GetTrampoline();
			void* cave = trampoline.allocate(code.getSize());
			std::memcpy(cave, code.getCode(), code.getSize());
			trampoline.write_branch<5>(from, reinterpret_cast<std::uintptr_t>(cave));
			REL::safe_fill(from + 5, REL::NOP, sizeof(kLoad) - 5);
			return true;
		}

		bool InstallHooks()
		{
			if (hooked)
				return true;
			if (!REL::Module::IsAE() || REL::Module::get().version() < SKSE::RUNTIME_SSE_1_6_1130) {
				logger::warn("[Dovakarn grass] off: made for game version 1.6.1170");
				return false;
			}
			// Our look at the groups stands in for the game's: not when another plugin has changed that one
			constexpr std::uint8_t kLook[]{ 0x48, 0x8B, 0xC4, 0x48, 0x89, 0x70, 0x10, 0x48, 0x89, 0x78, 0x18 };
			const std::uintptr_t table = REL::ID(238363).address(), look = REL::ID(76330).address();
			if (*reinterpret_cast<const std::uintptr_t*>(table + 0x34 * 8) != look || std::memcmp(reinterpret_cast<const void*>(look), kLook, sizeof(kLook))) {
				logger::warn("[Dovakarn grass] off: another plugin has taken over how grass is found in view");
				return false;
			}
			if (!HookDraw()) {
				logger::warn("[Dovakarn grass] off: the game's drawing of grass is not as we know it");
				return false;
			}
			const auto hook = [&]<class T>(T, std::size_t a_slot) {
				T::func = *reinterpret_cast<const std::uintptr_t*>(table + a_slot * 8);  // first: another thread may come by at once
				REL::Relocation<std::uintptr_t>{ table }.write_vfunc(a_slot, T::thunk);
			};
			hook(Shape_End{}, 0x0);
			hook(Shape_RemoveGroup{}, 0x3D);
			hook(Shape_OnVisible{}, 0x34);
			hooked = true;
			return true;
		}

		Switches Read()
		{
			const auto number = [](const char* a_key, int a_default, int a_min, int a_max) {
				for (const char* path : { DovakarnShadows::kIniPath, DovakarnShadows::kServerIniPath }) {
					char text[32]{};
					GetPrivateProfileStringA("GrassJoin", a_key, "", text, sizeof(text), path);
					char* end = text;
					const long value = std::strtol(text, &end, 10);
					if (end != text)
						return value >= a_min && value <= a_max ? static_cast<int>(value) : a_default;
				}
				return a_default;
			};
			const auto logs = [](const char* a_section) { return GetPrivateProfileIntA(a_section, "Log", 0, DovakarnShadows::kIniPath) != 0; };
			Switches read;
			read.enabled = number("Enabled", 0, 0, 1) != 0;
			read.mostRuns = static_cast<uint32_t>(number("MostMB", 512, 32, Store::kMostSize / 1024)) * 1024;
			read.copiesAFrame = static_cast<uint32_t>(number("CopiesAFrame", 192, 8, 4096));
			read.dropFaded = number("DropFaded", 1, 0, 1) != 0;
			read.bundles = number("Bundles", 1, 0, 1) != 0;
			read.thinFrom = static_cast<float>(number("ThinFrom", 6000, 0, 100000));
			read.thinLeast = static_cast<float>(number("ThinLeast", 25, 1, 100)) / 100;
			read.thinWider = static_cast<float>(number("ThinWider", 75, 0, 300)) / 100;
			read.log = logs("GrassJoin") || logs("Look") || logs("Wind");
			return read;
		}

		void Take(const Switches& a_read)
		{
			switches = a_read;
			store.most = switches.mostRuns;
			const bool wanted = switches.enabled && available;
			if (wanted && !hooked && !InstallHooks())
				available = false;
			const bool was = on.load();
			on.store(switches.enabled && available);
			if (was && !on.load()) {
				for (auto& [shape, known] : shapes)
					Return(*known);
				shapes.clear();
				bundles.clear();
				store.Close();
			}
			if (on.load() && !was)
				readyFrom = frame + kWaitFrames;
			sums = {};
			logger::info("[Dovakarn grass] {}: MostMB={} CopiesAFrame={} DropFaded={} Bundles={} ThinFrom={:.0f} ThinLeast={:.0f} ThinWider={:.0f} Log={}",
				on.load() ? "on, one draw for each type" : (switches.enabled ? "off" : "installed, off"), switches.mostRuns / 1024, switches.copiesAFrame, switches.dropFaded,
				switches.bundles, switches.thinFrom, switches.thinLeast * 100, switches.thinWider * 100, switches.log);
		}

		void Say()
		{
			LARGE_INTEGER frequency;
			QueryPerformanceFrequency(&frequency);
			const double toMs = 1000.0 / static_cast<double>(frequency.QuadPart), each = 1.0 / sums.frames;
			const auto a = [&](uint64_t a_sum) { return static_cast<double>(a_sum) * each; };
			logger::info(
				"[Dovakarn grass] {} frames: {} types, {:.2f} million tufts a frame (both passes; {:.2f} million left out far away); {:.0f} draws ({:.0f} in bundles) for {:.0f} of the game's, {:.0f} left to it, {:.0f} "
				"wholly faded out and not drawn, {:.0f} waiting for shaders; main thread {:.3f} ms a frame ({:.3f} finding, {:.3f} drawing), worst {:.2f}; store {} of {} MB "
				"in {} gaps, {} shapes, {} pieces copied, store made anew {} times, {} types handed back, {:.1f} with too many pieces",
				sums.frames, sums.seen.size(), a(sums.tufts) / 1e6, a(sums.thinned) / 1e6, a(sums.shapes), a(sums.bundled), a(sums.joined), a(sums.left), a(sums.gone), a(sums.waiting),
				static_cast<double>(sums.look + sums.draw) * toMs * each, static_cast<double>(sums.look) * toMs * each, static_cast<double>(sums.draw) * toMs * each,
				static_cast<double>(sums.worst) * toMs, store.Used() / 1024, store.Size() / 1024, store.Gaps(), shapes.size(), sums.copies, store.Moves(), sums.returns, a(sums.crowded));
		}
	}

	void Load()
	{
		available = true;
		const Switches read = Read();
		for (const auto* file : kFiles) {
			std::error_code ec;
			if (!std::filesystem::exists(file, ec)) {
				if (read.enabled)
					logger::warn("[Dovakarn grass] off: {} is not there", std::filesystem::path(file).string());
				available = false;
			}
		}
		std::lock_guard guard(lock);
		Take(read);
	}

	void Tick()
	{
		std::lock_guard guard(lock);
		if (seenRereads != DovakarnShadows::rereads) {
			seenRereads = DovakarnShadows::rereads;
			Take(Read());
		}
		if (!on.load(std::memory_order_relaxed))
			return;
		++frame;
		copies = switches.copiesAFrame;
		// Far too big for ten seconds or so: the card gets the room back, all of it where there is no grass (indoors)
		wideFrames = store.Wide() ? wideFrames + 1 : 0;
		if (wideFrames >= 600) {
			wideFrames = 0;
			if (!store.Used()) {
				store.Drop();
			} else {
				store.Shrink([](auto&& a_move) {
					for (auto& [shape, known] : shapes) {
						for (auto& piece : known->pieces)
							if (piece.runs)
								a_move(piece.firstRun, piece.runs);
						known->listed = 0;
					}
				});
			}
		}
		if (switches.log) {
			const int64_t now = Now();
			sums.worst = std::max(sums.worst, sums.now);
			sums.now = 0;
			++sums.frames;
			if (!sums.since)
				sums.since = now;
			LARGE_INTEGER frequency;
			QueryPerformanceFrequency(&frequency);
			if (now - sums.since >= frequency.QuadPart * 10) {
				Say();
				sums = {};
				sums.since = now;
			}
		}
	}

	bool HasTwin(const RE::BSShader& a_shader)
	{
		return on.load(std::memory_order_relaxed) && a_shader.shaderType.get() == RE::BSShader::Type::Grass;
	}
}
