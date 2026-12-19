#include "GrassCollision.h"

#include "DovakarnPerf.h"
#include "Globals.h"
#include "I18n/I18n.h"
#include "State.h"
#include "Utils/ActorUtils.h"
#include "Utils/D3D.h"

#include <unordered_map>

#define I18N_KEY_PREFIX "feature.grass_collision."

static constexpr uint MAX_BOUNDING_BOXES = 64;
static constexpr uint MAX_COLLISIONS_PER_BOUNDING_BOX = 64;
static constexpr uint MAX_COLLISIONS = MAX_BOUNDING_BOXES * MAX_COLLISIONS_PER_BOUNDING_BOX;
static constexpr float MAX_ACTOR_DISTANCE = 2048.0f;
static constexpr float MAX_ACTOR_SQ_DISTANCE = MAX_ACTOR_DISTANCE * MAX_ACTOR_DISTANCE;
static constexpr float MIN_COLLISION_RADIUS_DISTANCE_SCALE = 0.001f;

struct GrassCollisionActorCandidate
{
	RE::ActorHandle handle;
	float sqDistance;
};

// Dovakarn (2026-12-20, [Perf] GrassCollisionCache, off by default): the grass collision list without walking every actor's
// whole scene graph each frame. Upstream visits every node of each nearby actor's third-person 3D (hundreds of nodes, a
// std::function copied at each) to find the few with a collision object (the ragdoll bones), and works out each shape's
// radius again (two RTTI casts, six virtual projections). At Whiterun's gate with 40 characters that was 0.7 ms of the
// main thread a frame (local-tools/rea-findings/eng-main-2026-12-19.md, section 6; cs-grass-2026-12-20.md).
// With the switch on, a full walk records the path from the root to each node holding a collision object (child slot,
// the node's children array size and capacity, whether it held a collision object); the next frames follow only that
// path through the live tree, reading the collision objects found there, in the same order as the full walk. Nothing is
// held between frames but raw pointers used as keys (never followed) and slot numbers, so nothing is kept alive and
// nothing freed is read. A full walk is done again every GrassCollisionRefreshFrames frames (staggered per actor), at
// once when the actor's root changes, and at once when anything on the path differs (a slot empty, a children array
// resized or refilled, a collision object gone or new on the path). Only a collision object attached OFF the path,
// under a node whose children did not change, waits for the next full walk (at most GrassCollisionRefreshFrames frames).
// Each shape's radius is kept with the collision object, rigid body, Havok body and shape it came from, and worked out
// again when any of them changes; the centre is read from the body every frame, as upstream. Same upload, same look:
// GrassCollisionVerify=1 compares it with the full walk every frame.
namespace DovakarnGrass
{
	struct WalkNode
	{
		std::uint16_t childIndex;  // slot in the parent's children array (0 for the root)
		std::uint16_t capacity;    // the node's children array capacity, kNotNode when it is not a node
		std::uint16_t count;       // the node's non-empty children
		bool collision;            // the node had a collision object
		std::uint32_t subtree;     // entries in this node's recorded subtree, itself included
	};
	static constexpr std::uint16_t kNotNode = 0xFFFF;

	struct ShapeMemo
	{
		const void* collision = nullptr;
		const void* body = nullptr;
		const void* referenced = nullptr;
		RE::hkpRigidBody* hkpRigid = nullptr;  // upstream's cast result, nullptr when upstream skips the object
		const RE::hkpShape* shape = nullptr;
		bool shapeKnown = false;
		bool valid = false;
		float radius = 0.0f;
	};

	struct ActorWalk
	{
		const RE::NiAVObject* root = nullptr;  // a key only, never followed
		std::uint64_t nextFullWalk = 0;
		std::uint64_t lastSeen = 0;
		std::vector<WalkNode> nodes;  // recorded path, depth first, the root first
		std::vector<ShapeMemo> memos;  // one per collision object, in walk order
	};

	struct Stats
	{
		std::uint64_t frames = 0;
		std::uint64_t ticks = 0;
		std::uint64_t actors = 0;
		std::uint64_t shapes = 0;
		std::uint64_t fullWalks = 0;
		std::uint64_t forcedWalks = 0;
		std::uint64_t fullNodes = 0;
		std::uint64_t pathNodes = 0;
		std::uint64_t verified = 0;
		std::uint64_t mismatches = 0;
	};

	static std::unordered_map<std::uint32_t, ActorWalk> walks;
	static std::uint64_t frame = 0;
	static Stats stats{};

	// Upstream's Util::GetShapeBound, with the casts and the radius kept while the objects they came from are the same
	static bool ShapeBound(RE::bhkNiCollisionObject* a_object, ShapeMemo& a_memo, RE::NiPoint3& a_center, float& a_radius)
	{
		auto body = a_object->body.get();
		RE::bhkRigidBody* bhkRigid = body ? body->AsBhkRigidBody() : nullptr;
		if (!bhkRigid)
			return false;
		auto referenced = bhkRigid->referencedObject.get();
		if (a_memo.collision != a_object || a_memo.body != bhkRigid || a_memo.referenced != referenced) {
			a_memo = {};
			a_memo.collision = a_object;
			a_memo.body = bhkRigid;
			a_memo.referenced = referenced;
			RE::hkpRigidBody* hkpRigid = skyrim_cast<RE::hkpRigidBody*>(referenced);
			a_memo.hkpRigid = (hkpRigid && !skyrim_cast<RE::hkpListShape*>(hkpRigid)) ? hkpRigid : nullptr;
		}
		if (!a_memo.hkpRigid)
			return false;
		const RE::hkpShape* shape = a_memo.hkpRigid->collidable.GetShape();
		if (!a_memo.shapeKnown || a_memo.shape != shape) {
			a_memo.shapeKnown = true;
			a_memo.shape = shape;
			a_memo.valid = Util::ExtractShapeBound(shape, a_memo.radius);
		}
		if (!a_memo.valid)
			return false;
		RE::hkVector4 massCenter;
		bhkRigid->GetCenterOfMassWorld(massCenter);
		float massTrans[4];
		_mm_storeu_ps(massTrans, massCenter.quad);
		a_center = RE::NiPoint3(massTrans[0], massTrans[1], massTrans[2]) * RE::bhkWorld::GetWorldScaleInverse();
		a_radius = a_memo.radius;
		return true;
	}

	// The full walk, in RE::BSVisit::TraverseScenegraphCollision's order (a node's collision object, then its children
	// slot by slot, empty slots skipped), recording the nodes on the way to a collision object
	template <class F>
	static bool RecordWalk(RE::NiAVObject* a_object, std::uint16_t a_slot, std::vector<WalkNode>& a_nodes, F& a_visit)
	{
		++stats.fullNodes;
		const std::size_t at = a_nodes.size();
		a_nodes.push_back({});
		const auto collision = a_object->collisionObject.get();
		if (collision)
			a_visit(static_cast<RE::bhkNiCollisionObject*>(collision));
		bool keep = collision != nullptr;
		std::uint16_t capacity = kNotNode, count = 0;
		if (auto node = a_object->AsNode()) {
			auto& children = node->GetChildren();
			capacity = children.capacity();
			count = children.size();
			for (std::uint16_t i = 0; i < capacity; ++i) {
				if (auto child = children[i].get())
					keep |= RecordWalk(child, i, a_nodes, a_visit);
			}
		}
		if (!keep) {
			a_nodes.resize(at);
			return false;
		}
		a_nodes[at] = { a_slot, capacity, count, collision != nullptr, static_cast<std::uint32_t>(a_nodes.size() - at) };
		return true;
	}

	// Follows a recorded path through the live tree; false as soon as anything on it differs
	template <class F>
	static bool PathWalk(RE::NiAVObject* a_object, const std::vector<WalkNode>& a_nodes, std::size_t& a_at, F& a_visit)
	{
		++stats.pathNodes;
		const WalkNode& n = a_nodes[a_at];
		const std::size_t end = a_at + n.subtree;
		++a_at;
		const auto collision = a_object->collisionObject.get();
		if ((collision != nullptr) != n.collision)
			return false;
		if (collision && !a_visit(static_cast<RE::bhkNiCollisionObject*>(collision)))
			return false;
		auto node = a_object->AsNode();
		if (n.capacity == kNotNode)
			return node == nullptr;
		if (!node)
			return false;
		auto& children = node->GetChildren();
		if (children.capacity() != n.capacity || children.size() != n.count)
			return false;
		while (a_at < end) {
			auto child = children[a_nodes[a_at].childIndex].get();
			if (!child || !PathWalk(child, a_nodes, a_at, a_visit))
				return false;
		}
		return true;
	}

	// One actor's collision objects, in full-walk order, each handed to a_handle (a_shapes is the actor's output so far,
	// emptied when a path walk is abandoned part way)
	template <class H>
	static void WalkActor(RE::ActorHandle a_handle, RE::NiAVObject* a_root, eastl::vector<float4>& a_shapes, H& a_handle_object)
	{
		const std::uint32_t id = a_handle.native_handle();
		auto& walk = walks[id];
		const bool first = walk.lastSeen == 0 && walk.root == nullptr;
		walk.lastSeen = frame;
		bool full = walk.root != a_root || frame >= walk.nextFullWalk;
		if (!full && !walk.nodes.empty()) {
			std::size_t at = 0, memo = 0;
			auto visit = [&](RE::bhkNiCollisionObject* a_object) {
				if (memo >= walk.memos.size())
					return false;
				a_handle_object(a_object, walk.memos[memo++]);
				return true;
			};
			if (!PathWalk(a_root, walk.nodes, at, visit) || memo != walk.memos.size()) {
				a_shapes.clear();
				full = true;
				++stats.forcedWalks;
			}
		}
		if (full) {
			++stats.fullWalks;
			walk.root = a_root;
			walk.nodes.clear();
			walk.memos.clear();
			auto visit = [&](RE::bhkNiCollisionObject* a_object) {
				walk.memos.emplace_back();
				a_handle_object(a_object, walk.memos.back());
			};
			RecordWalk(a_root, 0, walk.nodes, visit);
			const std::uint64_t every = static_cast<std::uint64_t>(DovakarnPerf::settings.grassCollisionRefreshFrames);
			// The first walks of a crowd are spread over the next frames, so the full walks never bunch on one frame
			walk.nextFullWalk = frame + (first ? 1 + (id % every) : every);
		}
	}

	// Upstream's QueueCollisions body from the sorted candidates on: per actor its collision shapes, largest first, at
	// most MAX_COLLISIONS_PER_BOUNDING_BOX, as one bounding box, at most MAX_BOUNDING_BOXES. a_cached: the path walk
	static void Gather(const eastl::vector<GrassCollisionActorCandidate>& a_candidates, const RE::NiPoint3& a_cameraPosition, bool a_cached,
		eastl::vector<GrassCollision::BoundingBoxPacked>& a_boxes, eastl::vector<float4>& a_collisions)
	{
		using BoundingBoxPacked = GrassCollision::BoundingBoxPacked;
		a_boxes.reserve(MAX_BOUNDING_BOXES);
		a_collisions.reserve(MAX_COLLISIONS);

		uint collisionIndexExtent = 0;
		eastl::vector<float4> collisionShapes{};

		for (const auto& actorCandidate : a_candidates) {
			auto actor = actorCandidate.handle.get();
			if (actor && actor->Is3DLoaded()) {
				auto root = actor->Get3D(false);
				if (!root)
					continue;

				float distance = std::sqrt(actorCandidate.sqDistance);

				collisionShapes.clear();

				auto addShape = [&](RE::NiPoint3 centerPos, float radius) {
					if (radius < distance * MIN_COLLISION_RADIUS_DISTANCE_SCALE)
						return;

					centerPos -= a_cameraPosition;

					float4 data{};
					data.x = centerPos.x;
					data.y = centerPos.y;
					data.z = centerPos.z;
					data.w = radius;

					collisionShapes.push_back(data);
				};

				if (a_cached) {
					++stats.actors;
					auto handleObject = [&](RE::bhkNiCollisionObject* a_object, ShapeMemo& a_memo) {
						RE::NiPoint3 centerPos;
						float radius;
						if (ShapeBound(a_object, a_memo, centerPos, radius))
							addShape(centerPos, radius);
					};
					WalkActor(actorCandidate.handle, root, collisionShapes, handleObject);
				} else {
					RE::BSVisit::TraverseScenegraphCollision(root, [&](RE::bhkNiCollisionObject* a_object) -> RE::BSVisit::BSVisitControl {
						RE::NiPoint3 centerPos;
						float radius;
						if (Util::GetShapeBound(a_object, centerPos, radius))
							addShape(centerPos, radius);
						return RE::BSVisit::BSVisitControl::kContinue;
					});
				}

				std::sort(collisionShapes.begin(), collisionShapes.end(), [](const float4& a, const float4& b) {
					return a.w > b.w;
				});

				BoundingBoxPacked boundingBox;

				boundingBox.IndexStart = collisionIndexExtent;
				boundingBox.IndexEnd = collisionIndexExtent;

				uint boundingBoxCollisions = 0;

				for (const auto& data : collisionShapes) {
					a_collisions.push_back(data);

					float2 pointMin(data.x - data.w, data.y - data.w);
					float2 pointMax(data.x + data.w, data.y + data.w);

					boundingBox.MinExtent.x = std::min(boundingBox.MinExtent.x, pointMin.x);
					boundingBox.MinExtent.y = std::min(boundingBox.MinExtent.y, pointMin.y);

					boundingBox.MaxExtent.x = std::max(boundingBox.MaxExtent.x, pointMax.x);
					boundingBox.MaxExtent.y = std::max(boundingBox.MaxExtent.y, pointMax.y);

					boundingBox.IndexEnd++;

					boundingBoxCollisions++;

					if (boundingBoxCollisions == MAX_COLLISIONS_PER_BOUNDING_BOX)
						break;
				}

				if (boundingBox.IndexStart != boundingBox.IndexEnd) {
					a_boxes.push_back(boundingBox);
					collisionIndexExtent = boundingBox.IndexEnd;
					if (a_boxes.size() == MAX_BOUNDING_BOXES)
						break;
				}
			}
		}
	}

	static bool Same(const eastl::vector<GrassCollision::BoundingBoxPacked>& a_boxes, const eastl::vector<float4>& a_collisions,
		const eastl::vector<GrassCollision::BoundingBoxPacked>& b_boxes, const eastl::vector<float4>& b_collisions)
	{
		if (a_boxes.size() != b_boxes.size() || a_collisions.size() != b_collisions.size())
			return false;
		for (std::size_t i = 0; i < a_boxes.size(); ++i) {
			const auto &a = a_boxes[i], &b = b_boxes[i];
			if (a.MinExtent.x != b.MinExtent.x || a.MinExtent.y != b.MinExtent.y || a.MaxExtent.x != b.MaxExtent.x ||
				a.MaxExtent.y != b.MaxExtent.y || a.IndexStart != b.IndexStart || a.IndexEnd != b.IndexEnd)
				return false;
		}
		for (std::size_t i = 0; i < a_collisions.size(); ++i) {
			const auto &a = a_collisions[i], &b = b_collisions[i];
			if (a.x != b.x || a.y != b.y || a.z != b.z || a.w != b.w)
				return false;
		}
		return true;
	}

	static bool loggedCache = false;  // GrassCollisionCache in the window being counted

	// Every 600 frames, and at once (a part window) when GrassCollisionCache flips, so a window never mixes the two
	static void Log(bool a_flush)
	{
		if (stats.frames < 600 && !(a_flush && stats.frames > 0))
			return;
		LARGE_INTEGER freq;
		QueryPerformanceFrequency(&freq);
		const double n = static_cast<double>(stats.frames);
		logger::info("[Dovakarn] grass collision per frame over {} frames: main thread {:.1f} us, shapes uploaded {:.1f}; "
					 "GrassCollisionCache={}: actors {:.1f}, full walks {:.2f} (forced by a changed path {:.2f}), nodes on full "
					 "walks {:.0f}, nodes on path walks {:.0f}, actors remembered {}; verified frames {}, differing from the full walk {}",
			stats.frames, 1e6 * static_cast<double>(stats.ticks) / static_cast<double>(freq.QuadPart) / n,
			static_cast<double>(stats.shapes) / n, loggedCache, static_cast<double>(stats.actors) / n,
			static_cast<double>(stats.fullWalks) / n, static_cast<double>(stats.forcedWalks) / n, static_cast<double>(stats.fullNodes) / n,
			static_cast<double>(stats.pathNodes) / n, walks.size(), stats.verified, stats.mismatches);
		stats = {};
	}
}

NLOHMANN_DEFINE_TYPE_NON_INTRUSIVE_WITH_DEFAULT(
	GrassCollision::Settings,
	EnableGrassCollision,
	TrackRagdolls)

void GrassCollision::DrawSettings()
{
	if (ImGui::TreeNodeEx(T(TKEY("grass_collision"), "Grass Collision"), ImGuiTreeNodeFlags_DefaultOpen)) {
		ImGui::Checkbox(T(TKEY("enable"), "Enable Grass Collision"), (bool*)&settings.EnableGrassCollision);
		ImGui::TreePop();
	}
}

void GrassCollision::QueueCollisions()
{
	const auto& perf = DovakarnPerf::settings;
	// Dovakarn: the remembered walks go when the switch (or grass collision) is turned off
	if (!perf.grassCollisionCache || !settings.EnableGrassCollision) {
		if (!DovakarnGrass::walks.empty())
			DovakarnGrass::walks.clear();
	}

	if (!settings.EnableGrassCollision)
		return;

	// Dovakarn: LogGrassCollision times this function on the main thread (the verify walk below is left out)
	LARGE_INTEGER start{};
	if (perf.logGrassCollision) {
		if (perf.grassCollisionCache != DovakarnGrass::loggedCache) {
			DovakarnGrass::Log(true);
			DovakarnGrass::loggedCache = perf.grassCollisionCache;
		}
		QueryPerformanceCounter(&start);
	}
	++DovakarnGrass::frame;

	eastl::vector<GrassCollisionActorCandidate> actorCandidates{};
	RE::NiPoint3 cameraPosition = Util::GetEyePosition();

	auto addActorCandidate = [&](RE::ActorHandle a_handle) {
		auto actor = a_handle.get();
		if (actor && actor->Is3DLoaded()) {
			float sqDistance = cameraPosition.GetSquaredDistance(actor->GetPosition());
			if (sqDistance <= MAX_ACTOR_SQ_DISTANCE)
				actorCandidates.push_back({ a_handle, sqDistance });
		}
	};

	// Actor query code from po3 under MIT
	// https://github.com/powerof3/PapyrusExtenderSSE/blob/7a73b47bc87331bec4e16f5f42f2dbc98b66c3a7/include/Papyrus/Functions/Faction.h#L24C7-L46
	if (const auto processLists = RE::ProcessLists::GetSingleton(); processLists) {
		for (auto& actorHandle : processLists->highActorHandles) {
			addActorCandidate(actorHandle);
		}
	}

	if (auto player = RE::PlayerCharacter::GetSingleton()) {
		addActorCandidate(player->GetHandle());
	}

	std::sort(actorCandidates.begin(), actorCandidates.end(), [](const GrassCollisionActorCandidate& a, const GrassCollisionActorCandidate& b) {
		return a.sqDistance < b.sqDistance;
	});

	eastl::vector<BoundingBoxPacked> boundingBoxData{};
	eastl::vector<float4> collisionsData{};

	// Dovakarn: GrassCollisionCache=1 follows each actor's remembered path instead of walking its whole scene graph
	DovakarnGrass::Gather(actorCandidates, cameraPosition, perf.grassCollisionCache, boundingBoxData, collisionsData);

	if (perf.grassCollisionCache) {
		// Actors no longer gathered are forgotten (a returning actor gets a full walk)
		std::erase_if(DovakarnGrass::walks, [](const auto& a_walk) { return a_walk.second.lastSeen != DovakarnGrass::frame; });
	}

	if (perf.logGrassCollision) {
		LARGE_INTEGER end;
		QueryPerformanceCounter(&end);
		auto& stats = DovakarnGrass::stats;
		++stats.frames;
		stats.ticks += static_cast<std::uint64_t>(end.QuadPart - start.QuadPart);
		stats.shapes += collisionsData.size();
		if (perf.grassCollisionCache && perf.grassCollisionVerify) {
			eastl::vector<BoundingBoxPacked> fullBoxes{};
			eastl::vector<float4> fullCollisions{};
			DovakarnGrass::Gather(actorCandidates, cameraPosition, false, fullBoxes, fullCollisions);
			++stats.verified;
			if (!DovakarnGrass::Same(boundingBoxData, collisionsData, fullBoxes, fullCollisions)) {
				if (stats.mismatches++ == 0)
					logger::info("[Dovakarn] grass collision: first upload differing from the full walk this window: boxes {} vs {}, shapes {} vs {}",
						boundingBoxData.size(), fullBoxes.size(), collisionsData.size(), fullCollisions.size());
			}
		}
		DovakarnGrass::Log(false);
	}

	queuedBoundingBoxes = std::move(boundingBoxData);
	queuedCollisions = std::move(collisionsData);
}

void GrassCollision::Update()
{
	static Util::FrameChecker frameChecker;
	if (frameChecker.IsNewFrame()) {
		PerFrame perFrameData{};

		perFrameData.BoundingBoxCount = 0;

		static float2 prevCellID = { 0, 0 };

		auto eyePosNI = Util::GetEyePosition();
		static auto prevEyePosNI = eyePosNI;

		auto eyePos = float2{ eyePosNI.x, eyePosNI.y };

		float worldSize = 4096.0f;
		uint textureArrayDims = 512;

		float cellSize = worldSize / textureArrayDims;

		auto cellID = eyePos / cellSize;
		cellID = { round(cellID.x), round(cellID.y) };
		auto cellOrigin = cellID * cellSize;

		float2 cellIDDiff = prevCellID - cellID;
		prevCellID = cellID;

		perFrameData.PosOffset = cellOrigin - eyePos;

		perFrameData.ArrayOrigin = {
			((int)cellID.x - textureArrayDims / 2) % textureArrayDims,
			((int)cellID.y - textureArrayDims / 2) % textureArrayDims
		};

		perFrameData.ValidMargin = { (int)cellIDDiff.x, (int)cellIDDiff.y };

		perFrameData.TimeDelta = *globals::game::deltaTime * !globals::game::ui->GameIsPaused();

		perFrameData.CameraHeightDelta = prevEyePosNI.z - eyePosNI.z;

		perFrameData.BoundingBoxCount = std::min((uint)queuedBoundingBoxes.size(), MAX_BOUNDING_BOXES);

		auto context = globals::d3d::context;

		if (!queuedCollisions.empty()) {
			D3D11_MAPPED_SUBRESOURCE mapped;
			DX::ThrowIfFailed(context->Map(collisionInstances->resource.get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped));
			size_t bytes = sizeof(float4) * queuedCollisions.size();
			memcpy_s(mapped.pData, bytes, queuedCollisions.data(), bytes);
			context->Unmap(collisionInstances->resource.get(), 0);
		}

		if (perFrameData.BoundingBoxCount > 0) {
			D3D11_MAPPED_SUBRESOURCE mapped;
			DX::ThrowIfFailed(context->Map(collisionBoundingBoxes->resource.get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped));
			size_t bytes = sizeof(BoundingBoxPacked) * perFrameData.BoundingBoxCount;
			memcpy_s(mapped.pData, bytes, queuedBoundingBoxes.data(), bytes);
			context->Unmap(collisionBoundingBoxes->resource.get(), 0);
		}

		queuedBoundingBoxes.clear();
		queuedCollisions.clear();

		perFrame->Update(perFrameData);

		UpdateCollisionTexture();

		prevCellID = cellID;
		prevEyePosNI = eyePosNI;

		ID3D11Buffer* buffers[1];
		buffers[0] = perFrame->CB();
		context->VSSetConstantBuffers(5, ARRAYSIZE(buffers), buffers);

		ID3D11ShaderResourceView* srvs[] = { collisionTexture->srv.get() };
		context->VSSetShaderResources(100, ARRAYSIZE(srvs), srvs);
	}
}

void GrassCollision::LoadSettings(json& o_json)
{
	settings = o_json;
}

void GrassCollision::SaveSettings(json& o_json)
{
	o_json = settings;
}

void GrassCollision::RestoreDefaultSettings()
{
	settings = {};
}

void GrassCollision::PostPostLoad()
{
	Hooks::Install();
}

void GrassCollision::SetupResources()
{
	perFrame = new ConstantBuffer(ConstantBufferDesc<PerFrame>());

	{
		D3D11_TEXTURE2D_DESC texDesc = {
			.Width = 512,
			.Height = 512,
			.MipLevels = 1,
			.ArraySize = 1,
			.Format = DXGI_FORMAT_R16G16B16A16_FLOAT,
			.SampleDesc = { .Count = 1 },
			.Usage = D3D11_USAGE_DEFAULT,
			.BindFlags = D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_UNORDERED_ACCESS
		};

		D3D11_SHADER_RESOURCE_VIEW_DESC srvDesc = {
			.Format = texDesc.Format,
			.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D,
			.Texture2D = {
				.MostDetailedMip = 0,
				.MipLevels = 1 }
		};

		D3D11_UNORDERED_ACCESS_VIEW_DESC uavDesc = {
			.Format = texDesc.Format,
			.ViewDimension = D3D11_UAV_DIMENSION_TEXTURE2D,
			.Texture2D = { .MipSlice = 0 }
		};

		collisionTexture = new Texture2D(texDesc);
		collisionTexture->CreateSRV(srvDesc);
		collisionTexture->CreateUAV(uavDesc);
	}

	{
		D3D11_BUFFER_DESC sbDesc{};
		sbDesc.Usage = D3D11_USAGE_DYNAMIC;
		sbDesc.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
		sbDesc.BindFlags = D3D11_BIND_SHADER_RESOURCE;
		sbDesc.MiscFlags = D3D11_RESOURCE_MISC_BUFFER_STRUCTURED;
		sbDesc.StructureByteStride = sizeof(BoundingBoxPacked);
		sbDesc.ByteWidth = sizeof(BoundingBoxPacked) * MAX_BOUNDING_BOXES;
		collisionBoundingBoxes = eastl::make_unique<Buffer>(sbDesc, nullptr, "GrassCollision::BoundingBoxes");

		D3D11_SHADER_RESOURCE_VIEW_DESC srvDesc;
		srvDesc.Format = DXGI_FORMAT_UNKNOWN;
		srvDesc.ViewDimension = D3D11_SRV_DIMENSION_BUFFER;
		srvDesc.Buffer.FirstElement = 0;
		srvDesc.Buffer.NumElements = MAX_BOUNDING_BOXES;
		collisionBoundingBoxes->CreateSRV(srvDesc);
	}

	{
		D3D11_BUFFER_DESC sbDesc{};
		sbDesc.Usage = D3D11_USAGE_DYNAMIC;
		sbDesc.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
		sbDesc.BindFlags = D3D11_BIND_SHADER_RESOURCE;
		sbDesc.MiscFlags = D3D11_RESOURCE_MISC_BUFFER_STRUCTURED;
		sbDesc.StructureByteStride = sizeof(float4);
		sbDesc.ByteWidth = sizeof(float4) * MAX_COLLISIONS;
		collisionInstances = eastl::make_unique<Buffer>(sbDesc, nullptr, "GrassCollision::Instances");

		D3D11_SHADER_RESOURCE_VIEW_DESC srvDesc;
		srvDesc.Format = DXGI_FORMAT_UNKNOWN;
		srvDesc.ViewDimension = D3D11_SRV_DIMENSION_BUFFER;
		srvDesc.Buffer.FirstElement = 0;
		srvDesc.Buffer.NumElements = MAX_COLLISIONS;
		collisionInstances->CreateSRV(srvDesc);
	}
}

bool GrassCollision::HasShaderDefine(RE::BSShader::Type shaderType)
{
	switch (shaderType) {
	case RE::BSShader::Type::Grass:
		return true;
	default:
		return false;
	}
}

void GrassCollision::Hooks::MainUpdate_QueueCollisions::thunk()
{
	func();
	globals::features::grassCollision.QueueCollisions();
}

void GrassCollision::Hooks::BSGrassShader_SetupGeometry::thunk(RE::BSShader* This, RE::BSRenderPass* Pass, uint32_t RenderFlags)
{
	globals::features::grassCollision.Update();
	func(This, Pass, RenderFlags);
}

void GrassCollision::ClearShaderCache()
{
	if (collisionUpdateCS)
		collisionUpdateCS->Release();
	collisionUpdateCS = nullptr;
}

ID3D11ComputeShader* GrassCollision::GetCollisionUpdateCS()
{
	if (!collisionUpdateCS) {
		logger::debug("Compiling CollisionUpdateCS");
		collisionUpdateCS = static_cast<ID3D11ComputeShader*>(Util::CompileShader(L"Data\\Shaders\\GrassCollision\\CollisionUpdateCS.hlsl", {}, "cs_5_0"));
	}
	return collisionUpdateCS;
}

void GrassCollision::UpdateCollisionTexture()
{
	auto context = globals::d3d::context;

	if (!settings.EnableGrassCollision) {
		float clearColor[4] = { 0.0f, 0.0f, 0.0f, 0.0f };
		context->ClearUnorderedAccessViewFloat(collisionTexture->uav.get(), clearColor);
		return;
	}

	{
		ID3D11Buffer* buffers[1] = { *globals::game::perFrame };
		context->CSSetConstantBuffers(12, 1, buffers);
	}

	{
		ID3D11Buffer* buffers[1] = { perFrame->CB() };
		context->CSSetConstantBuffers(0, 1, buffers);

		ID3D11ShaderResourceView* srvs[] = {
			collisionBoundingBoxes->srv.get(),
			collisionInstances->srv.get(),
		};

		context->CSSetShaderResources(0, ARRAYSIZE(srvs), srvs);

		ID3D11UnorderedAccessView* uavs[] = { collisionTexture->uav.get() };
		context->CSSetUnorderedAccessViews(0, ARRAYSIZE(uavs), uavs, nullptr);

		context->CSSetShader(GetCollisionUpdateCS(), nullptr, 0);
		globals::profiler->BeginPass("GrassCollision::CollisionUpdate");
		context->Dispatch(512 / 8, 512 / 8, 1);
		globals::profiler->EndPass();
	}

	context->CSSetShader(nullptr, nullptr, 0);

	ID3D11Buffer* null_buffer = nullptr;
	context->CSSetConstantBuffers(0, 1, &null_buffer);

	ID3D11UnorderedAccessView* null_uavs[1] = { nullptr };
	context->CSSetUnorderedAccessViews(0, 1, null_uavs, nullptr);
}
#undef I18N_KEY_PREFIX
