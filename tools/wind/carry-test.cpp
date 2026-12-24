// Dovakarn: cloth comes along with a body that is put down somewhere else, and does not stretch (src/Dovakarn/ClothCarry.h), with bodies of
// our own in place of Bullet's, which need its library. Run by tools/wind/cloth-test.py.
#include "../../src/Dovakarn/ClothCarry.h"

#include <cstdio>
#include <memory>

using namespace DovakarnWind;

static int failed = 0, ran = 0;
static void Check(bool ok, const char* what, double value = 0, double limit = 0)
{
	++ran;
	if (!ok)
		++failed, std::printf("FAILED: %s (%g, limit %g)\n", what, value, limit);
}

struct Body;
struct Joint
{
	Body *a, *b;
	Pin pin;
	Body& getRigidBodyA() { return *a; }
	Body& getRigidBodyB() { return *b; }
};
struct Body
{
	bool moved = false;  // by the game, and not by the cloth's own physics
	float mass = 0.05f;
	btTransform at = btTransform::getIdentity(), before = btTransform::getIdentity();
	btVector3 velocity{ 0, 0, 0 }, turning{ 0, 0, 0 }, velocityBefore{ 9, 9, 9 }, turningBefore{ 9, 9, 9 };
	std::vector<Joint*> joints;

	bool isStaticOrKinematicObject() const { return moved; }
	float getInvMass() const { return moved ? 0 : 1 / mass; }
	const btTransform& getWorldTransform() const { return at; }
	const btVector3& getLinearVelocity() const { return velocity; }
	const btVector3& getAngularVelocity() const { return turning; }
	void setWorldTransform(const btTransform& t) { at = t; }
	void setInterpolationWorldTransform(const btTransform& t) { before = t; }
	void setLinearVelocity(const btVector3& v) { velocity = v; }
	void setAngularVelocity(const btVector3& v) { turning = v; }
	void setInterpolationLinearVelocity(const btVector3& v) { velocityBefore = v; }
	void setInterpolationAngularVelocity(const btVector3& v) { turningBefore = v; }
	int getNumConstraintRefs() const { return static_cast<int>(joints.size()); }
	Joint* getConstraintRef(int i) { return joints[i]; }
};

// Somebody with a cloak of three rows of six, the hems joined to one another and the top row held by the shoulders
struct Person
{
	std::vector<std::unique_ptr<Body>> bodies;
	std::vector<std::unique_ptr<Joint>> joints;
	Body* shoulders[3];
	Body* cloth[3][5];
	Body* leg;

	Body* Add(bool moved, float x, float y, float z)
	{
		auto& body = *bodies.emplace_back(std::make_unique<Body>());
		body.moved = moved;
		body.at.setOrigin({ x, y, z });
		return &body;
	}
	// (a cloak's joints sit in the middle of the lower piece; the hems are tied to one another with room to give)
	void Join(Body* a, Body* b, bool holds = true)
	{
		auto* joint = joints.emplace_back(std::make_unique<Joint>(Joint{ a, b, { holds, { 0, 0, 0 }, b->at.inverse() * a->at.getOrigin() } })).get();
		a->joints.push_back(joint), b->joints.push_back(joint);
	}
	explicit Person(float x, float y)
	{
		leg = Add(true, x, y, 30);
		for (int row = 0; row < 3; ++row) {
			shoulders[row] = Add(true, x + 15.0f * (row - 1), y - 8, 110);
			for (int i = 0; i < 5; ++i) {
				cloth[row][i] = Add(false, x + 15.0f * (row - 1), y - 12 - 2.0f * i, 92 - 18.0f * i);
				cloth[row][i]->velocity = { 0, 0, -20 };
				Join(cloth[row][i], i ? cloth[row][i - 1] : shoulders[row]);
			}
		}
		Join(cloth[1][4], cloth[0][4], false), Join(cloth[1][4], cloth[2][4], false);
	}
	// The game puts them there within this step, turned by so much, as hdtSMP64 tells its bodies
	void Put(const btVector3& to, float turn, float seconds)
	{
		const btQuaternion turned({ 0, 0, 1 }, turn);
		const btVector3 feet = leg->at.getOrigin() * btVector3(1, 1, 0);
		for (auto& body : bodies)
			if (body->moved) {
				body->velocity = (quatRotate(turned, body->at.getOrigin() - feet) + to - body->at.getOrigin()) / seconds;
				body->turning = btVector3(0, 0, turn) / seconds;
			}
	}
	std::vector<Body*> Jumped(float seconds) const
	{
		std::vector<Body*> jumped;
		for (auto& body : bodies)
			if (body->moved && Jumps(body->velocity, seconds))
				jumped.push_back(body.get());
		return jumped;
	}
	std::uint32_t Hold()
	{
		std::uint32_t count = 0;
		for (auto* held : shoulders)
			count += HoldTogether(*held, [](Joint& joint) { return joint.pin; });
		return count;
	}
	// The most any piece is longer than it was made, 1 is not at all
	float Stretch() const
	{
		float most = 0;
		for (auto& joint : joints)
			if (joint->pin.holds)
				most = std::max(most, (joint->a->at.getOrigin() - joint->b->at.getOrigin()).length() / joint->pin.onB.length());
		return most;
	}
	float Longest() const
	{
		float most = 0;
		for (auto& joint : joints)
			most = std::max(most, (joint->a->at.getOrigin() - joint->b->at.getOrigin()).length());
		return most;
	}
};

// A body as the game draws it: parts on parts, each with its own place on the one before
struct Place
{
	btTransform at = btTransform::getIdentity();
	Place operator*(const Place& o) const { return { at * o.at }; }
};
struct Part
{
	Place local, world;
	bool node = true;
	std::vector<std::unique_ptr<Part>> children;

	std::vector<std::unique_ptr<Part>>& GetChildren() { return children; }
	Part* AsNode() { return node ? this : nullptr; }
	Part* Add(const btVector3& at, bool isNode = true)
	{
		auto& part = *children.emplace_back(std::make_unique<Part>());
		part.local.at.setOrigin(at), part.node = isNode;
		return &part;
	}
};

int main()
{
	const float step = 1 / 60.0f;

	{
		Part body;
		body.world.at = btTransform(btQuaternion({ 0, 0, 1 }, 1.5708f), { 5000, 100, 40 });
		Part *hips = body.Add({ 0, 0, 70 }), *spine = hips->Add({ 0, 0, 40 }), *cloth = spine->Add({ 0, -10, 0 }), *hem = cloth->Add({ 0, -5, -80 }), *skin = body.Add({ 0, 0, 0 }, false);
		body.children.emplace_back();  // (the game leaves holes where something was taken off)
		for (auto* part : { hips, spine, cloth, hem })
			part->world.at.setOrigin({ 1000, 100, 100 });
		StandUp(body);
		Check((hem->world.at.getOrigin() - btVector3(5015, 100, 70)).length() < 0.1f, "in the picture of a jump the cloth is on the body, behind the way it faces", hem->world.at.getOrigin().x(), 5015);
		Check((spine->world.at.getOrigin() - btVector3(5000, 100, 150)).length() < 0.1f && (skin->world.at.getOrigin() - btVector3(5000, 100, 40)).length() < 0.1f, "...and so is all else of it");
	}

	{
		Person person(1000, 2000), neighbour(1030, 2010);
		const float before = person.Longest();
		person.Put({ 1000, 3200, 40 }, 0, step);
		const auto jumped = person.Jumped(step);
		Check(jumped.size() == 4, "everything the game moves on somebody who is put down elsewhere counts as a jump", static_cast<double>(jumped.size()), 4);
		const auto hung = CarryAlong(jumped, step);
		Check(hung == 15, "the whole cloak comes along, each piece once", hung, 15);
		Check(std::abs(person.Longest() - before) < 0.01f, "...no longer than it was", person.Longest(), before);
		const auto hem = person.cloth[1][4]->at.getOrigin();
		Check((hem - btVector3(1000, 3180, 60)).length() < 0.01f, "...and hangs where it hung", (hem - btVector3(1000, 3180, 60)).length(), 0.01);
		Check(person.cloth[1][4]->velocity.length() == 0 && person.shoulders[0]->velocity.length() == 0 && person.cloth[0][0]->velocityBefore.length() == 0, "...at rest");
		Check((person.cloth[2][3]->before.getOrigin() - person.cloth[2][3]->at.getOrigin()).length() == 0, "...in both places Bullet keeps");
		Check((neighbour.cloth[1][4]->at.getOrigin() - btVector3(1030, 1990, 20)).length() < 0.01f && neighbour.cloth[1][4]->velocity.length() > 0, "whoever stands beside them keeps their own");
		Check(person.Jumped(step).empty(), "the next step is none");
	}
	for (const float turn : { 0.5f, 1.5708f, 3.0f }) {
		Person person(-500, 300);
		const float before = person.Longest();
		person.Put({ -9000, 12000, -2000 }, turn, step);
		CarryAlong(person.Jumped(step), step);
		const btVector3 feet(-9000, 12000, -2000), hem = person.cloth[1][4]->at.getOrigin() - feet;
		const btVector3 meant = quatRotate(btQuaternion({ 0, 0, 1 }, turn), btVector3(0, -20, 20));
		Check((hem - meant).length() < 0.1f, "put down facing another way the cloak is still behind them", (hem - meant).length(), 0.1);
		Check(std::abs(person.Longest() - before) < 0.05f, "...as long as it was", person.Longest(), before);
	}
	{
		Person person(0, 0);
		person.Put({ 0, 500 * step, 0 }, 0.2f, step);
		Check(person.Jumped(step).empty(), "a sprint is no jump");
		person.Put({ 0, 2500 * step, 0 }, 0, step);
		Check(person.Jumped(step).empty(), "nor a dragon's dive");
		person.Put({ 0, 30, 0 }, 0, 1 / 200.0f);
		Check(person.Jumped(1 / 200.0f).empty(), "nor a small correction, however fast");
		person.Put({ 0, 130, 0 }, 0, step);
		Check(person.Jumped(step).size() == 4, "a correction of two steps' length is one");
		person.shoulders[0]->velocity = { std::nanf(""), 0, 0 };
		Check(person.Jumped(step).size() == 3, "a body that is nowhere is left alone");
	}

	{
		Person person(1000, 2000);
		person.cloth[1][2]->at.getOrigin() += btVector3(2, 2, 0);
		const auto hem = person.cloth[1][4]->at.getOrigin();
		Check(person.Hold() == 0 && person.cloth[1][4]->at.getOrigin() == hem && person.cloth[1][4]->velocity.z() == -20, "cloth that hangs and blows as it should is not touched", person.Stretch());
	}
	for (const btVector3 pull : { btVector3(40, 0, 0), btVector3(0, -60, 25), btVector3(9, 300, -30) }) {
		// A gust or an arm has the lower half of one row, faster the lower
		Person person(1000, 2000);
		for (int i = 2; i < 5; ++i) {
			person.cloth[0][i]->at.getOrigin() += pull * static_cast<float>(i - 1);
			person.cloth[0][i]->velocity = pull * (10.0f * static_cast<float>(i - 1));
		}
		const auto other = person.cloth[2][4]->at.getOrigin();
		const float before = person.Stretch();
		Check(person.Hold() == 3, "each piece that came off its joint is brought back, once");
		Check(before > 1.6f && person.Stretch() <= 1 + kMostGap + 1e-3f, "...and nothing is longer than cloth may get", person.Stretch(), 1 + kMostGap);
		const btVector3 apart = person.cloth[0][3]->at.getOrigin() - person.cloth[0][2]->at * person.cloth[0][3]->joints[0]->pin.onB;
		Check(apart.dot(pull) > 0, "...still blown the same way", apart.dot(pull));
		Check((person.cloth[0][3]->velocity - person.cloth[0][2]->velocity).dot(apart) < 0.5f, "...and no longer on its way apart", (person.cloth[0][3]->velocity - person.cloth[0][2]->velocity).dot(apart), 0.5);
		Check((person.cloth[0][4]->before.getOrigin() - person.cloth[0][4]->at.getOrigin()).length() == 0, "...in both places Bullet keeps");
		Check(person.cloth[2][4]->at.getOrigin() == other, "the row beside it hangs as it hung");
		Check(person.Hold() == 0, "and it stays so");
	}
	{
		Person person(0, 0);
		auto* belly = person.Add(false, 0, 40, 80);  // (a man's, on springs)
		belly->mass = 1;
		person.Join(belly, person.leg);
		belly->at.getOrigin() += btVector3(0, 90, 0);
		person.cloth[1][4]->at.setOrigin({ std::nanf(""), 0, 0 });
		std::uint32_t count = HoldTogether(*person.leg, [](Joint& joint) { return joint.pin; }) + person.Hold();
		Check(count == 0 && belly->at.getOrigin().y() == 130, "what is heavy is no cloth, and a piece that is nowhere is left alone", count);
	}
	std::printf("cloth carried along and held together: %d checks, %d failed\n", ran, failed);
	return failed ? 1 : 0;
}
