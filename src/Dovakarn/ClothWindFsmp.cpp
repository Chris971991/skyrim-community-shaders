#include "ClothWindFsmp.h"

// As hdtSMP64 is built (its CMakeLists.txt and its Bullet port): the bodies it hands over are laid out by these headers
#ifndef BT_USE_SSE_IN_API
#	define BT_USE_SSE_IN_API
#endif
#pragma warning(push, 0)
#include <BulletDynamics/ConstraintSolver/btGeneric6DofSpring2Constraint.h>  // extern/bullet3-headers
#include <BulletDynamics/Dynamics/btRigidBody.h>
#pragma warning(pop)

#include "ClothCarry.h"

#include <array>
#include <atomic>
#include <mutex>

// hdtSMP64's plugin interface 2.0.0, as its src/PluginAPI.h lays it out. Every function is named, in its order, called or not: this
// compiler puts functions of one name together in the table, last one first, so leaving one out would call another in its place.
namespace hdt
{
	struct PreStepEvent
	{
		const btAlignedObjectArray<btCollisionObject*>& objects;
		float timeStep;
	};
	struct PostStepEvent
	{
		const btAlignedObjectArray<btCollisionObject*>& objects;
		float timeStep;
	};
	using IPreStepListener = RE::BSTEventSink<PreStepEvent>;
	using IPostStepListener = RE::BSTEventSink<PostStepEvent>;

	class PluginInterface
	{
	public:
		struct Version
		{
			int major, minor, patch;
		};
		struct VersionInfo
		{
			Version interfaceVersion;
			Version bulletVersion;
		};
		static constexpr std::uint32_t kStartup = 0;  // the message that brings this object

		virtual ~PluginInterface() = default;
		virtual const VersionInfo& getVersionInfo() const = 0;
		virtual void addListener(IPreStepListener*) = 0;
		virtual void removeListener(IPreStepListener*) = 0;
		virtual void addListener(IPostStepListener*) = 0;
		virtual void removeListener(IPostStepListener*) = 0;
	};
}

namespace
{
	std::mutex lock;  // the main thread writes, hdtSMP64's worker reads: both only copy
	DovakarnWind::GpuWind shared;
	std::array<DovakarnWind::Wearer, DovakarnWind::kMostWearers> people;
	std::size_t peopleCount = 0;
	float strength = 0;
	std::atomic<bool> blowing = false;

	std::atomic<std::uint32_t> steps = 0, pushed = 0, strongest = 0;  // for the log: steps with wind in them, bodies pushed, most force
	std::atomic<std::uint32_t> jumps = 0, carried = 0;                 // ...bodies that were put somewhere else, pieces of cloth that came along
	std::atomic<std::uint32_t> broughtBack = 0;                        // ...times a piece had come off its joint
	std::uint32_t frames = 0;

	// Where everybody near stood when they were last drawn, in the order the game lists them
	struct Drawn
	{
		RE::FormID id;
		std::uint32_t picture;
		RE::NiPoint3 at;
	};
	std::vector<Drawn> drawn;
	std::uint32_t picture = 0;
	bool listening = false, tells = false;

	// How far the farthest piece of somebody's cloth is from them, 0 without any (hdtSMP64 names the bones it brings to a body so)
	float FarthestCloth(RE::NiNode& a_node, const RE::NiPoint3& a_from)
	{
		float most = 0;
		for (auto& child : a_node.GetChildren()) {
			if (!child)
				continue;
			if (std::string_view(child->name).starts_with("hdtSSEPhysics_AutoRename_Armor_"))
				most = std::max(most, child->world.translate.GetDistance(a_from));
			if (auto* node = child->AsNode())
				most = std::max(most, FarthestCloth(*node, a_from));
		}
		return most;
	}

	// Whoever is put down somewhere else takes their cloth along (ClothCarry.h). The bodies the game moves know by now where they go, and
	// nothing of the step has been reckoned yet
	void Carry(const hdt::PreStepEvent& a_event) noexcept
	{
		static std::vector<btRigidBody*> jumped;  // one worker, one step at a time
		jumped.clear();
		for (int i = 0; i < a_event.objects.size(); ++i)
			if (btRigidBody* body = btRigidBody::upcast(a_event.objects[i]); body && body->isKinematicObject() && DovakarnWind::Jumps(body->getLinearVelocity(), a_event.timeStep))
				jumped.push_back(body);
		if (jumped.empty())
			return;
		carried += DovakarnWind::CarryAlong(jumped, a_event.timeStep);
		jumps += static_cast<std::uint32_t>(jumped.size());
	}

	// Called on hdtSMP64's worker while it holds its own lock, just before a step. Nothing may throw.
	struct Listener : hdt::IPreStepListener
	{
		RE::BSEventNotifyControl ProcessEvent(const hdt::PreStepEvent* a_event, RE::BSTEventSource<hdt::PreStepEvent>*) noexcept override
		{
			if (!a_event)
				return RE::BSEventNotifyControl::kContinue;
			Carry(*a_event);
			if (!blowing.load(std::memory_order_acquire))
				return RE::BSEventNotifyControl::kContinue;
			DovakarnWind::GpuWind wind;
			std::array<DovakarnWind::Wearer, DovakarnWind::kMostWearers> wearers;
			std::size_t wearerCount;
			float share;
			{
				std::lock_guard guard(lock);
				wind = shared;
				share = strength;
				wearerCount = peopleCount;
				std::copy_n(people.begin(), wearerCount, wearers.begin());
			}
			std::uint32_t count = 0;
			float most = 0;
			const auto& objects = a_event->objects;
			for (int i = 0; i < objects.size(); ++i) {
				btRigidBody* body = btRigidBody::upcast(objects[i]);
				if (!body || body->isStaticOrKinematicObject() || !(body->getInvMass() > 0))
					continue;
				const btVector3& at = body->getWorldTransform().getOrigin();
				const DovakarnWind::Vec3 place{ at.x(), at.y(), at.z() };
				const auto force = DovakarnWind::ClothForce(wind, place, 1 / body->getInvMass(), share, DovakarnWind::WhoWears(wearers.data(), wearerCount, place));
				if (force.x == 0 && force.y == 0 && force.z == 0)
					continue;
				body->applyCentralForce(btVector3(force.x, force.y, force.z));
				++count;
				most = std::max(most, DovakarnWind::Length(force));
			}
			if (count) {
				++steps;
				pushed += count;
				if (const auto whole = static_cast<std::uint32_t>(most); whole > strongest)
					strongest = whole;
			}
			return RE::BSEventNotifyControl::kContinue;
		}
	} listener;

	// How hdtSMP64's joint holds: a cloak's has no room to give along any side but at the hem, where the rows are tied loosely
	DovakarnWind::Pin PinOf(btTypedConstraint& a_joint)
	{
		if (a_joint.getConstraintType() != D6_SPRING_2_CONSTRAINT_TYPE || !a_joint.isEnabled())
			return {};
		auto& joint = static_cast<btGeneric6DofSpring2Constraint&>(a_joint);
		btVector3 least, most;
		joint.getLinearLowerLimit(least);
		joint.getLinearUpperLimit(most);
		return { least.fuzzyZero() && most.fuzzyZero(), joint.getFrameOffsetA().getOrigin(), joint.getFrameOffsetB().getOrigin() };
	}

	// Called on hdtSMP64's worker while it holds its own lock, just after a step and before its cloth is written into anybody. Nothing may throw.
	struct AfterListener : hdt::IPostStepListener
	{
		RE::BSEventNotifyControl ProcessEvent(const hdt::PostStepEvent* a_event, RE::BSTEventSource<hdt::PostStepEvent>*) noexcept override
		{
			if (!a_event)
				return RE::BSEventNotifyControl::kContinue;
			for (int i = 0; i < a_event->objects.size(); ++i)
				if (btRigidBody* body = btRigidBody::upcast(a_event->objects[i]); body && body->isKinematicObject() && body->getNumConstraintRefs())
					broughtBack += DovakarnWind::HoldTogether(*body, PinOf);
			return RE::BSEventNotifyControl::kContinue;
		}
	} afterListener;

	void OnMessage(SKSE::MessagingInterface::Message* a_message)
	{
		if (!a_message || a_message->type != hdt::PluginInterface::kStartup || !a_message->data)
			return;
		auto* fsmp = static_cast<hdt::PluginInterface*>(a_message->data);
		const auto& [is, bullet] = fsmp->getVersionInfo();
		if (is.major != 2 || bullet.major != 3 || bullet.minor != 24) {
			logger::warn("[Dovakarn wind] gusts leave cloth alone: hdtSMP64's interface is {}.{}.{} with Bullet {}.{}, this was written for 2 with 3.24",
				is.major, is.minor, is.patch, bullet.major, bullet.minor);
			return;
		}
		fsmp->addListener(&listener);
		fsmp->addListener(&afterListener);
		listening = true;
		logger::info("[Dovakarn wind] gusts push cloth too (hdtSMP64's interface {}.{}.{})", is.major, is.minor, is.patch);
	}
}

void DovakarnClothWind::Listen()
{
	if (!SKSE::GetMessagingInterface()->RegisterListener("hdtSMP64", OnMessage))
		logger::info("[Dovakarn wind] gusts leave cloth alone: hdtSMP64 is not there");
}

void DovakarnClothWind::Publish(const DovakarnWind::GpuWind& a_wind, float a_strength, std::span<const DovakarnWind::Wearer> a_wearers, bool a_log)
{
	const bool any = a_strength > 0 && (DovakarnWind::ClothBlows(a_wind) || !a_wearers.empty());  // in still air cloth is held off the legs all the same
	if (any) {
		std::lock_guard guard(lock);
		shared = a_wind;
		strength = a_strength;
		peopleCount = std::min(a_wearers.size(), people.size());
		std::copy_n(a_wearers.begin(), peopleCount, people.begin());
	}
	blowing.store(any, std::memory_order_release);
	tells = a_log;

	if (a_log && ++frames >= 600) {
		frames = 0;
		if (const auto count = carried.exchange(0))
			logger::info("[Dovakarn wind] cloth: {} pieces came along with {} parts of a body that was put somewhere else", count, jumps.exchange(0));
		if (const auto count = broughtBack.exchange(0))
			logger::info("[Dovakarn wind] cloth: a piece was brought back to its joint {} times", count);
		if (const auto count = steps.exchange(0))
			logger::info("[Dovakarn wind] cloth: gusts pushed {} bodies in {} steps, at most with {}; {} people near, the first of them open to {:.2f} of the weather",
				pushed.exchange(0), count, strongest.exchange(0), a_wearers.size(), a_wearers.empty() ? 1.0f : a_wearers.front().open);
	}
}

void DovakarnClothWind::BeforeDrawing()
{
	const float* seconds = globals::game::deltaTime;
	if (!listening || !seconds || !(*seconds > 0))
		return;
	++picture;
	std::size_t next = 0;
	const auto look = [&](RE::Actor* a_actor) {
		auto* body = a_actor && a_actor->Is3DLoaded() ? a_actor->Get3D(false) : nullptr;
		auto* root = body ? body->AsNode() : nullptr;
		if (!root)
			return;
		const auto id = a_actor->GetFormID();
		const auto at = root->world.translate;
		auto known = next < drawn.size() && drawn[next].id == id ? drawn.begin() + next : std::ranges::find(drawn, id, &Drawn::id);
		if (known == drawn.end())
			known = drawn.insert(drawn.end(), { id, 0, at });
		next = static_cast<std::size_t>(known - drawn.begin()) + 1;
		const auto way = at - known->at;
		const bool jumped = known->picture + 1 == picture && DovakarnWind::Jumps(btVector3(way.x, way.y, way.z) / *seconds, *seconds);
		known->picture = picture;
		known->at = at;
		if (!jumped)
			return;
		const float before = FarthestCloth(*root, at);
		if (before == 0)
			return;
		DovakarnWind::StandUp(*root);
		if (tells)
			logger::info("[Dovakarn wind] cloth: {:08X} is drawn {:.0f} units from where they were a frame ago; their cloth was {:.0f} units from them and is {:.0f}", id, way.Length(), before, FarthestCloth(*root, at));
	};
	look(globals::game::player);
	if (const auto* lists = RE::ProcessLists::GetSingleton())
		for (const auto& handle : lists->highActorHandles)
			look(handle.get().get());
	std::erase_if(drawn, [](const Drawn& a_drawn) { return a_drawn.picture != picture; });
}

void DovakarnClothWind::Clear()
{
	blowing.store(false, std::memory_order_release);
}
