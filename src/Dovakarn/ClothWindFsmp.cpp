#include "ClothWindFsmp.h"

#include "ClothWind.h"

// As hdtSMP64 is built (its CMakeLists.txt and its Bullet port): the bodies it hands over are laid out by these headers
#ifndef BT_USE_SSE_IN_API
#	define BT_USE_SSE_IN_API
#endif
#pragma warning(push, 0)
#include <BulletDynamics/Dynamics/btRigidBody.h>  // extern/bullet3-headers
#pragma warning(pop)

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
	float strength = 0;
	std::atomic<bool> blowing = false;

	std::atomic<std::uint32_t> steps = 0, pushed = 0, strongest = 0;  // for the log: steps with a gust in them, bodies pushed, most force
	std::uint32_t frames = 0;

	// Called on hdtSMP64's worker while it holds its own lock, just before a step. Forces are all it may change, and nothing may throw.
	struct Listener : hdt::IPreStepListener
	{
		RE::BSEventNotifyControl ProcessEvent(const hdt::PreStepEvent* a_event, RE::BSTEventSource<hdt::PreStepEvent>*) noexcept override
		{
			if (!a_event || !blowing.load(std::memory_order_acquire))
				return RE::BSEventNotifyControl::kContinue;
			DovakarnWind::GpuWind wind;
			float share;
			{
				std::lock_guard guard(lock);
				wind = shared;
				share = strength;
			}
			std::uint32_t count = 0;
			float most = 0;
			const auto& objects = a_event->objects;
			for (int i = 0; i < objects.size(); ++i) {
				btRigidBody* body = btRigidBody::upcast(objects[i]);
				if (!body || body->isStaticOrKinematicObject() || !(body->getInvMass() > 0))
					continue;
				const btVector3& at = body->getWorldTransform().getOrigin();
				const auto force = DovakarnWind::ClothForce(wind, { at.x(), at.y(), at.z() }, 1 / body->getInvMass(), share);
				if (force.x == 0 && force.y == 0)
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
		logger::info("[Dovakarn wind] gusts push cloth too (hdtSMP64's interface {}.{}.{})", is.major, is.minor, is.patch);
	}
}

void DovakarnClothWind::Listen()
{
	if (!SKSE::GetMessagingInterface()->RegisterListener("hdtSMP64", OnMessage))
		logger::info("[Dovakarn wind] gusts leave cloth alone: hdtSMP64 is not there");
}

void DovakarnClothWind::Publish(const DovakarnWind::GpuWind& a_wind, float a_strength, bool a_log)
{
	const bool any = a_strength > 0 && a_wind.windOrigin[3] >= 1;
	if (any) {
		std::lock_guard guard(lock);
		shared = a_wind;
		strength = a_strength;
	}
	blowing.store(any, std::memory_order_release);

	if (a_log && ++frames >= 600) {
		frames = 0;
		if (const auto count = steps.exchange(0))
			logger::info("[Dovakarn wind] cloth: gusts pushed {} bodies in {} steps, at most with {}", pushed.exchange(0), count, strongest.exchange(0));
	}
}

void DovakarnClothWind::Clear()
{
	blowing.store(false, std::memory_order_release);
}
