#pragma once

// Dovakarn fork of Community Shaders (GPL-3.0 with the Modding and Linking exceptions): cloth comes along with somebody who is put down
// somewhere else. Written by the Dovakarn team, 2026-12-24.
//
// hdtSMP64 lays cloth out afresh after a loading screen and on a new body only. Whoever is put down elsewhere without one (staff's Bring to
// me, a ride, somebody the server sets right) left their cloak behind for a moment: it was dragged after them, 176 times its length, and
// then hung through their legs for good (24/12/2026). So everything that hangs on a body that jumps goes the same way in the same moment,
// as it hung, and at rest.
//
// hdtSMP64 works a frame's cloth out after that frame's drawing, and writes it just before the next one's. Somebody who is put elsewhere in
// between is drawn once with every bone it moves (cloth, legs, spine) still at the old place. So in that one picture the whole body stands
// as its animation has it, the cloth in the shape it was made in (StandUp); from the next on it hangs as it was carried.
//
// And cloth does not stretch (HoldTogether, 2026-12-25). Bullet works the joints of a cloak out in sixteen goes, and a hard gust, or a cloak
// caught behind an arm or a leg, is more than they can take back: in a thunderstorm one was pulled to 2.35 times its length for a tenth of a
// second, one of somebody who stepped back into it to 2.47. So after every step, before anything of it is drawn, whatever came apart is
// brought back to its joint, from the shoulders down to the hem.
//
// Only what Bullet's headers hold is called, and only the members the test's own bodies have too (tools/wind/carry-test.cpp).

#include <LinearMath/btTransform.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <vector>

namespace DovakarnWind
{
	inline constexpr float kJumpFar = 64;     // units in one step
	inline constexpr float kJumpFast = 4000;  // ...and units a second: a dragon in a dive does 2,500
	inline constexpr float kMostGap = 0.25f;  // of its own length that a piece of cloth may come off its joint. As it hangs and blows: up to 0.2
	inline constexpr float kThinCloth = 0.2f;  // a cloak's bones weigh 0.05. What is heavier is no cloth, and has springs of its own

	// Whether a body the game moves is not carried there but put there. After a hitch somebody who runs looks as if they were: their cloth
	// comes along as it hung, which does no harm
	inline bool Jumps(const btVector3& a_velocity, float a_seconds)
	{
		const float speed = a_velocity.length();
		return std::isfinite(speed) && speed > kJumpFast && speed * a_seconds > kJumpFar;
	}

	// Where such a body stands after the step (Bullet's own reckoning stops at an eighth of a turn)
	inline btTransform After(const btTransform& a_from, const btVector3& a_velocity, const btVector3& a_turning, float a_seconds)
	{
		btTransform to = a_from;
		to.setOrigin(a_from.getOrigin() + a_velocity * a_seconds);
		const float turning = a_turning.length();
		if (std::isfinite(turning) && turning * a_seconds > 1e-4f)
			to.setRotation(btQuaternion(a_turning / turning, turning * a_seconds) * a_from.getRotation());
		return to;
	}

	template <class Body>
	void LayDown(Body& a_body, const btTransform& a_at)
	{
		const btVector3 none(0, 0, 0);
		a_body.setWorldTransform(a_at);
		a_body.setInterpolationWorldTransform(a_at);
		a_body.setLinearVelocity(none);
		a_body.setAngularVelocity(none);
		a_body.setInterpolationLinearVelocity(none);
		a_body.setInterpolationAngularVelocity(none);
	}

	// Puts each of these bodies where it will be, and everything that hangs on it by its joints along with it. How many hung there
	template <class Body>
	std::uint32_t CarryAlong(const std::vector<Body*>& a_jumped, float a_seconds)
	{
		std::vector<Body*> brought, next;
		std::uint32_t count = 0;
		for (Body* held : a_jumped) {
			const btTransform from = held->getWorldTransform(), to = After(from, held->getLinearVelocity(), held->getAngularVelocity(), a_seconds);
			const btTransform way = to * from.inverse();
			LayDown(*held, to);
			next.assign(1, held);
			while (!next.empty()) {
				Body* body = next.back();
				next.pop_back();
				for (int i = 0; i < body->getNumConstraintRefs(); ++i) {
					auto* joint = body->getConstraintRef(i);
					Body* other = &joint->getRigidBodyA() == body ? &joint->getRigidBodyB() : &joint->getRigidBodyA();
					if (other->isStaticOrKinematicObject() || std::ranges::find(brought, other) != brought.end())
						continue;
					LayDown(*other, way * other->getWorldTransform());
					brought.push_back(other);
					next.push_back(other);
					++count;
				}
			}
		}
		return count;
	}

	// A joint that lets two pieces turn on each other and never part: where it sits on the one and on the other
	struct Pin
	{
		bool holds = false;
		btVector3 onA{ 0, 0, 0 }, onB{ 0, 0, 0 };
	};

	// Everything thin that hangs on this body by such joints, no further off them than kMostGap, and no longer on its way apart. a_pinOf
	// tells a joint's Pin. How many had come apart
	template <class Body, class PinOf>
	std::uint32_t HoldTogether(Body& a_held, PinOf&& a_pinOf)
	{
		std::vector<Body*> seen, next(1, &a_held);
		std::uint32_t count = 0;
		while (!next.empty()) {
			Body* body = next.back();
			next.pop_back();
			for (int i = 0; i < body->getNumConstraintRefs(); ++i) {
				auto* joint = body->getConstraintRef(i);
				const bool isA = &joint->getRigidBodyA() == body;
				Body* other = isA ? &joint->getRigidBodyB() : &joint->getRigidBodyA();
				if (other->isStaticOrKinematicObject() || !(other->getInvMass() * kThinCloth >= 1) || std::ranges::find(seen, other) != seen.end())
					continue;
				const Pin pin = a_pinOf(*joint);
				if (!pin.holds)
					continue;
				seen.push_back(other);
				next.push_back(other);
				btTransform at = other->getWorldTransform();
				const btVector3 apart = at * (isA ? pin.onB : pin.onA) - body->getWorldTransform() * (isA ? pin.onA : pin.onB);
				const float gap = apart.length(), most = kMostGap * (pin.onA.length() + pin.onB.length());
				if (!std::isfinite(gap) || !(most > 0) || gap <= most * 1.001f)
					continue;
				at.setOrigin(at.getOrigin() - apart * (1 - most / gap));
				other->setWorldTransform(at);
				other->setInterpolationWorldTransform(at);
				const btVector3 away = apart / gap;
				if (const float parting = (other->getLinearVelocity() - body->getLinearVelocity()).dot(away); parting > 0) {
					other->setLinearVelocity(other->getLinearVelocity() - away * parting);
					other->setInterpolationLinearVelocity(other->getLinearVelocity());
				}
				++count;
			}
		}
		return count;
	}

	// Every part under this one where the parts it hangs on put it, whatever was written into it since
	template <class Node>
	void StandUp(Node& a_node)
	{
		for (auto& child : a_node.GetChildren()) {
			if (!child)
				continue;
			child->world = a_node.world * child->local;
			if (auto* node = child->AsNode())
				StandUp(*node);
		}
	}
}
