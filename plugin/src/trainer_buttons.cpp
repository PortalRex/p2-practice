// The button glitch for a person who plays Orange alone.
//
// Over the network Orange's commands reach the host in bursts, and now and then two of them run in one server
// tick. A player who lands on a floor button with one command and has hopped off it with the next then presses
// and releases it within that tick: the button sends its pressed output and its released one together, and a map
// whose released output closes something after a delay that the pressed one cancels keeps the thing open for good
// (Team Retrieval's bridge). Routes are built on it.
//
// In split screen it cannot happen: both players are at this computer, every tick runs exactly one command of
// each, and the release always comes a tick after the press. So for the person on Orange, with the bot as
// partner, the trainer stands in for the lag: a floor button they were on for one tick only (the same hop, as
// short as split screen lets it be) is given its press and its release at once, as the bot's are when it follows
// a run that did the glitch (trainer_drive.cpp). Blue is the host in a real game and gets no such help.
#include <cmath>
#include <cstring>
#include <vector>

#include "trainer_internal.h"

namespace trainer {

bool g_logButtons = false;  // development: "prac_debug buttons 1" prints every press and release watched

namespace {

struct WatchedButton {
	int entIndex = 0;
	bool down = false;
	int downTicks = 0;      // for how many ticks in a row it has been seen down
	bool byPerson = false;  // the person was on it, alone, when it went down
};
std::vector<WatchedButton> g_buttons;
int g_watchedCursor = -1;  // the run tick the buttons were last looked at
int g_listedCursor = -1;   // ... and the one the level's buttons were last listed at

// Whether a player (feet at `feet`) is on a floor button: over its plate, about standing on it
bool OnButton(const Vec3 &feet, const Vec3 &button) {
	constexpr float kAcross = 80, kBelow = 24, kAbove = 72;  // a plate is about 96 wide; a player 32
	float dx = feet.x - button.x, dy = feet.y - button.y, dz = feet.z - button.z;
	return std::sqrt(dx * dx + dy * dy) <= kAcross && dz >= -kBelow && dz <= kAbove;
}

void ListButtons() {
	std::vector<WatchedButton> found;
	engine::FloorButton button;
	for (int ent = engine::MaxClients() + 1; ent < engine::EntityLimit(); ent++) {
		if (!engine::GetFloorButton(ent, button)) continue;
		WatchedButton watched;
		watched.entIndex = ent;
		for (const WatchedButton &known : g_buttons)
			if (known.entIndex == ent) watched = known;
		found.push_back(watched);
	}
	g_buttons = std::move(found);
}

}  // namespace

void WatchButtonGlitch() {
	const Slot *person = nullptr, *partner = nullptr;
	for (size_t i = 0; i < g.slots.size() && i < g.route.actors.size(); i++) {
		if (!g.slots[i].entIndex) continue;
		if (g.slots[i].human && g.route.actors[i].team == route::kTeamOrange) person = &g.slots[i];
		else partner = &g.slots[i];
	}
	if (!g.botPartner || g.replaying || !person) return;
	engine::PlayerState me, other;
	if (!engine::GetPlayer(person->entIndex, me)) return;
	bool otherThere = partner && engine::GetPlayer(partner->entIndex, other);

	// (a tick that doesn't follow the one last looked at, a new attempt or a save state come back, starts afresh)
	bool fresh = g_watchedCursor != g.cursor - 1;
	g_watchedCursor = g.cursor;
	constexpr int kListEvery = 120;
	if (fresh || g_listedCursor < 0 || g.cursor - g_listedCursor >= kListEvery || g.cursor < g_listedCursor) {
		if (fresh) g_buttons.clear();
		ListButtons();
		g_listedCursor = g.cursor;
	}

	for (WatchedButton &b : g_buttons) {
		engine::FloorButton now;
		if (!engine::GetFloorButton(b.entIndex, now)) continue;
		if (g_logButtons && std::fabs(me.origin.x - now.origin.x) < 120 && std::fabs(me.origin.y - now.origin.y) < 120 && std::fabs(me.origin.z - now.origin.z) < 120)
			engine::Print("[buttons] tick %d: you %.1f %.1f %.2f from %d, speed %.0f %.0f %.0f, %s, button %s\n", engine::TickCount(), me.origin.x - now.origin.x,
			              me.origin.y - now.origin.y, me.origin.z - now.origin.z, b.entIndex, me.velocity.x, me.velocity.y, me.velocity.z,
			              (me.flags & 1) ? "on the ground" : "in the air", now.down ? "down" : "up");
		if (fresh) {
			b.down = now.down;
			b.downTicks = now.down ? 2 : 0;  // (down since before the look: not a hop)
			b.byPerson = false;
			continue;
		}
		if (now.down) {
			if (!b.down) {
				b.downTicks = 0;
				b.byPerson = OnButton(me.origin, now.origin) && !(otherThere && OnButton(other.origin, now.origin));
				if (g_logButtons)
					engine::Print("[buttons] tick %d: %s %d down (you %s it)\n", engine::TickCount(), now.className, b.entIndex, b.byPerson ? "on" : "not on");
			}
			b.downTicks++;
		} else if (b.down) {
			if (g_logButtons) engine::Print("[buttons] tick %d: %s %d up after %d tick%s\n", engine::TickCount(), now.className, b.entIndex, b.downTicks, b.downTicks == 1 ? "" : "s");
			if (b.downTicks == 1 && b.byPerson) {
				engine::Script("::PP.PressAndReleaseAt(\"%s\",%.1f,%.1f,%.1f,%d)", now.className, now.origin.x, now.origin.y, now.origin.z, person->entIndex);
				Flash(1.0f, "BUTTON GLITCH");
				engine::Print("Button glitch: pressed and released in one tick, as with a partner over the network.\n");
			}
			b.downTicks = 0;
		}
		b.down = now.down;
	}
}

}  // namespace trainer
