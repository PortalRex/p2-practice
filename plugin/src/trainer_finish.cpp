// Where the players are against the run, the finish, and the game's finish board.
#include "trainer_internal.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <string>

namespace trainer {

// The route tick a player is level with: the point of the recorded path they are at. Candidates are the ticks
// from where they were a tick ago to two seconds on; each is scored by its distance to the player, plus a cost
// for skipping far ahead (the path may come back to the same spot later), plus a slight pull towards the
// record's own clock (where the record stood still, standing there too means being level with it, not behind).
int FindProgress(int actor, Vec3 pos, int previous) {
	constexpr int kBack = 3, kAhead = 120, kFreeAhead = 8;
	constexpr float kSkipCost = 1.5f;    // units per tick skipped beyond the free ones
	constexpr float kClockPull = 0.05f;  // units per tick away from the record's clock
	constexpr float kLost = 300;
	int best = previous;
	float bestScore = 1e30f, bestDistance = 1e30f;
	int from = std::max(g.route.firstTick, previous - kBack), to = std::min(g.route.timerEnd, previous + kAhead);
	for (int tick = from; tick <= to; tick++) {
		const Sample &s = g.route.At(actor, tick);
		if (!s.present) continue;
		float distance = Distance(s.pos, pos);
		float score = distance + kSkipCost * std::max(0, tick - previous - kFreeAhead) + kClockPull * std::abs(tick - std::min(g.cursor, g.route.timerEnd));
		if (score < bestScore) {
			bestScore = score;
			bestDistance = distance;
			best = tick;
		}
	}
	if (bestDistance <= kLost) return best;
	// Nowhere near that stretch (a shortcut, a fall, a different way round): wherever on the route is nearest
	for (int tick = g.handover; tick <= g.route.timerEnd; tick++) {
		const Sample &s = g.route.At(actor, tick);
		if (!s.present) continue;
		float distance = Distance(s.pos, pos);
		if (distance < bestDistance) {
			bestDistance = distance;
			best = tick;
		}
	}
	return best;
}

void RecordBest(std::map<int, int> &table, int key, int ticks, bool &isBest) {
	auto it = table.find(key);
	isBest = it == table.end() || ticks < it->second;
	if (isBest) table[key] = ticks;
}

void TrackPlayers() {
	for (size_t a = 0; a < g.slots.size(); a++) {
		Slot &slot = g.slots[a];
		if (!slot.entIndex || slot.finished || (!slot.human && !g.replaying)) continue;
		engine::PlayerState state;
		if (!engine::GetPlayer(slot.entIndex, state)) continue;
		slot.progress = FindProgress(static_cast<int>(a), state.origin, slot.progress);

		// Entering the next part: report this one
		while (slot.part + 1 < static_cast<int>(g.route.segments.size()) && slot.progress >= g.route.segments[slot.part].endTick) {
			const route::Segment &part = g.route.segments[slot.part];
			int ticks = LiveTick() - slot.partStart;
			int record = part.endTick - std::max(part.startTick, g.handover);
			bool best = false;
			if (!g.replaying && part.startTick >= g.handover) RecordBest(g.bestPart, slot.part, ticks, best);
			char text[128];
			snprintf(text, sizeof(text), "PART %d%s%s%s%s%s", slot.part + 1, kDot, route::FormatHundredths(route::Hundredths(ticks)).c_str(), kDot,
			         Gap(ticks, record).c_str(), best && g.attempts > 1 ? "  \xC2\xB7  BEST" : "");
			if (g_set.hud) Say(slot.entIndex, kChFlash, 2.5f, text);
			slot.part++;
			slot.partStart = LiveTick();
		}

		// (while the Challenge Mode flags stand, they are the finish: see WatchFlags)
		const Sample &end = g.route.At(static_cast<int>(a), g.route.timerEnd);
		float toEnd = Distance(state.origin, end.pos);
		// (a replay runs on a few ticks past its end while the flags stand, to see when it touches them: NoteReplayAtFlags)
		constexpr int kReplayFlagsTicks = 10;
		bool arrived = g.replaying ? g.cursor >= LastDrivenTick() + (g.flagsUp ? kReplayFlagsTicks : 0)
		                           : !g.flagsUp && (toEnd < kFinishRadius || (slot.progress >= g.route.timerEnd - 2 && toEnd < 2 * kFinishRadius));
		// (a whole run: a level ends when the game leaves it for the next, which is where the run's demo of it ends)
		if (FullGameHasNextLevel()) arrived = false;
		if (arrived) {
			slot.finished = true;
			// (a replay ends where its run ends, by definition; a person where they were seen arriving)
			slot.finishCursor = g.replaying ? LastDrivenTick() : LiveTick();
			slot.progress = g.route.timerEnd;  // level with the run's finish: the gap shown is now the gap in time
		}
	}
}

// The attempt is over: the time it would have made, next to the run's. From a part, the run's time up to the
// handover counts as the person's own (what the clock has been showing all along).
void Finish(bool atFlags) {
	int finish = 0;
	for (const Slot &slot : g.slots)
		if (slot.finished) finish = std::max(finish, slot.finishCursor);
	int ticks = finish - g.handover;
	bool best = false;
	if (!g.replaying) {
		RecordBest(g.bestFromTick, g.handover, ticks, best);
		Result result;
		result.part = g.segment;
		result.seconds = (finish - g.route.timerStart) * g.route.tickInterval;
		result.gap = (finish - g.route.timerEnd) * g.route.tickInterval;
		result.best = best;
		result.flags = atFlags;
		if (g.results.size() >= kResultsKept) g.results.erase(g.results.begin());
		g.results.push_back(result);
	}
	// (the clock and the gap stay up with their final values; the flash says what ended the attempt)
	UpdateHud(kLingerSeconds);
	Flash(4, std::string(atFlags ? "FLAGS" : "FINISH") + kDot + ShowAt(finish) +
	             (best && g.attempts > 1 ? std::string(kDot) + "PERSONAL BEST" : ""));
	engine::Print("%s from part %d: %s%s, record %s (%s)\n", g.replaying ? "Replayed run" : "Attempt", g.segment + 1,
	              ShowAt(finish).c_str(), atFlags ? " at the flags" : "", ShowAt(g.route.timerEnd).c_str(),
	              Gap(finish - g.route.timerStart, g.route.timerEnd - g.route.timerStart).c_str());
	ReleaseUseKeys();
	SetDuckKey(false);
	g.mode = Mode::Done;
	g.doneTicks = 0;
}

// A save state that holds the demo being recorded (it couldn't be stopped for it: see StopDemoForSnapshot) goes as
// soon as anyone reaches the flags. SAR stops that demo a quarter of a second later and renames it with the time,
// which the open file would make fail, and SAR's error closes the game. Without the save state the demo is closed
// for real and renamed as usual; a retry after the finish restarts the level. (Called from every frame, paused or
// not, in every mode: the board pauses the game, and a run watched to its end or replayed reaches the flags too.)
void DropSnapshotAtFlags() {
	bool holdsDemo = (g.save.handover >= 0 && g.save.holdsDemo) || (g.save.baseCursor >= 0 && g.save.baseHoldsDemo);
	if (!holdsDemo || !g.flagsUp || engine::EntityExists(kEndNode)) return;
	DropSnapshot();
	engine::Print("At the flags: the save state is dropped so the demo can be closed (the next attempt restarts the level).\n");
}

// The person as Orange beside the bot, and SAR's times at the flags (its speedrun splits, the "mtriggers", and the
// demo it stops and names at the finish).
//
// The game marks the flags as touched per robot: blue's mark, orange's mark, and the level ends when both are set.
// SAR reads the same two marks per player of this computer, the first for the host and the second for the
// split-screen player, since the host is always Blue. Here the host is Orange. So the bot's touch (Blue) set the mark
// SAR takes for the host's, and SAR ignored the person's own touch: no split for it and no end of its run (or, with
// the person first, the bot's touch was ignored the same way).
//
// So the marks don't stay: after the first touch they are cleared, and the trainer remembers who it was. SAR then
// sees the other player's touch as what it is, that player's first. That touch doesn't end the level any more (the
// game finds one mark only), so the trainer ends it: the first player touches the flags once more with the marks
// as SAR expects them of a last touch (SAR ends its run there), and again with both set, which SAR ignores and
// the game takes for the finish. True when that happened in this call.
bool KeepFlagsForSar() {
	if (!g.flagsUp || !g.route.coop) return false;
	engine::FlagsState flags;
	engine::PlayerState host, other;
	if (!engine::GetFlags(flags) || !engine::GetPlayer(1, host) || host.team != engine::kTeamOrange) return false;
	int bot = 0;
	for (int i = 2; i <= engine::MaxClients() && !bot; i++)
		if (engine::GetPlayer(i, other) && other.bot && other.team == engine::kTeamBlue) bot = i;
	if (!bot || flags.blue == flags.orange) return false;  // (no touch since the last look; or both in one tick: the game's finish)
	int toucher = flags.orange ? 1 : bot;
	if (!g.flagsFirstToucher || g.flagsFirstToucher == toucher) {
		g.flagsFirstToucher = toucher;
		engine::SetFlagsTouched(false, false);
		return false;
	}
	// The second player is there. For SAR the first one's mark is the other robot's: clear, with its partner's set.
	// (SAR takes the time of its run's end from the host's Challenge Mode clock, and reads it a tick on: the clock is
	// put a tick before the second touch, and the end comes out on that touch's own tick. Measured: Behind the
	// Scenes, the person's split at the flags and SAR's end 16.583 both, the trainer's time 16.58.)
	int first = g.flagsFirstToucher;
	g.flagsFirstToucher = 0;
	if (g.mode == Mode::Run) engine::SetChallengeSeconds(1, std::max(0, FlagsTick() - 1 - g.route.timerStart) * g.route.tickInterval);
	engine::SetFlagsTouched(first == bot, first == 1);
	engine::TouchFlags(first);
	engine::SetFlagsTouched(true, true);
	engine::TouchFlags(first);
	return true;
}

// Practice over with one player at the flags: they get that player's mark back, and the game ends the level by
// itself again when the other one arrives
void GiveBackFlagsTouch() {
	engine::FlagsState flags;
	if (g.flagsFirstToucher && engine::GetFlags(flags) && !flags.blue && !flags.orange)
		engine::SetFlagsTouched(g.flagsFirstToucher != 1, g.flagsFirstToucher == 1);
	g.flagsFirstToucher = 0;
}

// In Challenge Mode the level's finish is its flags: the game puts an end node at the exit, ends the timer when
// a player touches it (in co-op, when both have), and removes it. With cheats on the game shows no time, so
// the attempt's own is shown instead: what the flags would have said. The node is watched for its removal (the
// touch was in the tick just simulated); a finish takes the flags away for good, so the next attempt reloads.
bool WatchFlags() {
	// (the flags the trainer has just had touched for the finish are still there until the frame is over)
	bool finished = KeepFlagsForSar();
	if (!g.flagsUp || (!finished && engine::EntityExists(kEndNode))) return false;
	DropSnapshotAtFlags();
	g.flagsUp = false;
	g.flagsGone = true;
	return true;
}

// A replayed run is carried through the flags by the trainer, as its players went: the game's flags then say when
// it got there, measured exactly as an attempt's finish is. That time must be the replayed demo's own; this is the
// check that the trainer's clock and the demos' agree (prac_replay of the loaded run itself: "0 ticks").
void NoteReplayAtFlags() {
	const Route &replayed = g.replay;
	int tick = DriverTick(FlagsTick());
	int off = tick - replayed.timerEnd;
	engine::Print("Replayed run at the flags: %s (its demo: %s, %+d tick%s)\n", replayed.Show(tick - replayed.timerStart).c_str(),
	              replayed.Show(replayed.timerEnd - replayed.timerStart).c_str(), off, off == 1 || off == -1 ? "" : "s");
}

void FinishAtFlags() {
	for (Slot &slot : g.slots) {
		if (!slot.entIndex || !slot.human || slot.finished) continue;
		slot.finished = true;
		slot.finishCursor = FlagsTick();
		slot.progress = g.route.timerEnd;
	}
	TellBoard();
	Finish(true);
}

// The game's finish board shows the time of the run it recorded, so "-" here: at a finish at the flags it is
// told the attempt's time instead. Once, at the finish only: the board also keeps the best value it was ever
// told as the player's own entry in its list, so a running time sent earlier would stand there in its place.
// The board fills its Final box once, when it opens, from the best time it was told for the level. The game
// opens it ("leaderboard_open 1" sent to the players' consoles) in the frame the flags are touched, and the
// plugin only sees the touch a frame later: the board would be up before the time reaches it, and say "-".
// So while an attempt runs towards the flags, that command is held back (HoldBoard), and it goes out here,
// right after the time.
void TellBoard() {
	if (ChallengeMode() && !g.replaying) {
		// The time of the tick just simulated (the finish's own), in hundredths as the board shows times
		engine::SendScoreboard(-1, g.route.ShownHundredths(FlagsTick() - g.route.timerStart));
	}
	engine::ReleaseClientCommands();
	g.boardHeldFrames = 0;
}

// What happens to a command the server sends to a player's console. The finish board's opening waits for
// TellBoard while an attempt of the person's own runs towards the flags. The start board (the game sends
// "+leaderboard 4" a few seconds into every Challenge Mode level) never opens during practice: it pauses the game
// until closed, and an attempt taken over early in the level had that pause land around the handover. (The
// trainer used to close it a frame later; now it doesn't come at all.)
engine::ClientCommandFate HoldBoard(const char *command) {
	if (!strcmp(command, "leaderboard_open 1") && g.mode == Mode::Run && !g.replaying && ChallengeMode() && g.flagsUp)
		return engine::ClientCommandFate::Hold;
	if (!strncmp(command, "+leaderboard", 12) && g.hasRoute && MapMatches() && ((g.mode != Mode::Idle && g.mode != Mode::Done) || g.autoPart >= 0)) {
		g.startScreenClosed = true;
		return engine::ClientCommandFate::Drop;
	}
	return engine::ClientCommandFate::Send;
}

// A held board that no finish came for (the flags went some other way) goes out after a few frames anyway
void ReleaseStaleBoard() {
	if (engine::HeldClientCommands() == 0) return;
	if (++g.boardHeldFrames < kBoardHoldFrames) return;
	engine::ReleaseClientCommands();
	g.boardHeldFrames = 0;
}

}  // namespace trainer
