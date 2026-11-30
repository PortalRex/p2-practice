// A whole run, level after level (prac_run): the demos of a full-game run played back to back, outside Challenge
// Mode. Each level is practiced from its start against that level's demos; the game's own trip to the next level
// carries the practice on to the next demos, and the time against the run adds up from level to level.
//
// What is different from one run of one level:
//   - the level is not restarted to line the attempt up with it. The attempt starts in the level as it came, on
//     the level's own clock, a moment after its load: so a level's time counts from its load to the next one's,
//     for the person as for the run.
//   - there is no finish to reach within the level: the level's end is the game leaving it.
//   - saves stay on. A full-game run loads saves (that is why a level can be several demos: playlist.h), and so
//     may the person: a save loaded in the middle of a level, or a death, leaves the attempt running where it was.
#include <algorithm>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <string>
#include <vector>

#include "playlist.h"
#include "trainer_internal.h"

namespace trainer {
namespace {

struct FullGame {
	bool active = false;
	std::vector<playlist::Level> levels;
	int level = -1;         // the one being played (index into levels), -1 before the first
	int played = 0;         // levels played to their end
	int totalDelta = 0;     // ticks behind the run (ahead: negative) over the levels played to their end

	// The level being left, noted when the game shuts it down: it counts once the next level turns out to be the
	// run's (and not the menu, or the same level again)
	bool leaving = false;
	int leavingDelta = 0;
	int leavingTicks = 0;
	std::string leavingName;

	// An attempt that was under way when its level went away and came back (a save loaded, a death)
	bool resume = false;
	int resumeCursor = 0, resumeHandover = 0;
	std::vector<Slot> resumeSlots;
};
FullGame g_run;

std::string FolderFor(const std::string &name) {
	namespace fs = std::filesystem;
	std::string game = engine::GameDirectory();
	std::error_code ec;
	for (const std::string &path : {name, game + "/" + name, game + "/demos/" + name})
		if (fs::is_directory(fs::u8path(path), ec)) return path;
	return "";
}

// Where the run restarted a level, it has that level several times in a row: the last of them is the one that
// went on to the next level, and the one to play against
int LastOfItsLevel(int index) {
	int count = static_cast<int>(g_run.levels.size());
	while (index + 1 < count && !_stricmp(g_run.levels[index + 1].map.c_str(), g_run.levels[index].map.c_str())) index++;
	return index;
}

// The level of the run that the game has just loaded: the next visit of that map after the level being played,
// else the first one anywhere in the run. -1 when the run has none.
int LevelFor(const char *mapName) {
	int count = static_cast<int>(g_run.levels.size());
	for (int i = g_run.level + 1; i < count; i++)
		if (!_stricmp(g_run.levels[i].map.c_str(), mapName)) return LastOfItsLevel(i);
	for (int i = 0; i <= g_run.level && i < count; i++)
		if (!_stricmp(g_run.levels[i].map.c_str(), mapName)) return LastOfItsLevel(i);
	return -1;
}

std::string Signed(int ticks) {
	return (ticks < 0 ? "-" : "+") + route::FormatHundredths(route::Hundredths(std::abs(ticks)));
}

bool UseLevel(int index) {
	Route route;
	std::string error;
	if (!playlist::Load(g_run.levels[index], route, error)) {
		engine::Warn("Couldn't read level %d of the run (%s): %s\n", index + 1, g_run.levels[index].map.c_str(), error.c_str());
		return false;
	}
	g_run.level = index;
	UseRoute(std::move(route));
	// (from the level's start, by itself, as soon as the level runs)
	g.autoPart = 0;
	g.autoSeconds = -1;
	g.autoWatch = false;
	g.waitTicks = 0;
	return true;
}

}  // namespace

bool FullGameActive() { return g_run.active; }

bool FullGameHasNextLevel() {
	if (!g_run.active) return false;
	for (int i = g_run.level + 1; i < static_cast<int>(g_run.levels.size()); i++)
		if (_stricmp(g_run.levels[i].map.c_str(), g.route.map.c_str())) return true;
	return false;
}

std::string FullGameLine() {
	if (!g_run.active || g_run.level < 0) return "";
	char text[96];
	if (g_run.played > 0)
		snprintf(text, sizeof(text), "LEVEL %d/%d%sRUN %s", g_run.level + 1, static_cast<int>(g_run.levels.size()), kDot, Signed(g_run.totalDelta).c_str());
	else snprintf(text, sizeof(text), "LEVEL %d/%d", g_run.level + 1, static_cast<int>(g_run.levels.size()));
	return text;
}

void FullGameStop() {
	if (!g_run.active) return;
	if (g_run.played > 0)
		engine::Print("The run is put away after %d level%s: %s against it.\n", g_run.played, g_run.played == 1 ? "" : "s", Signed(g_run.totalDelta).c_str());
	g_run = FullGame{};
}

bool FullGameResumes() { return g_run.active && g_run.resume; }

bool FullGameTakeResume() {
	if (!g_run.active || !g_run.resume) return false;
	g_run.resume = false;
	g.cursor = g_run.resumeCursor;
	g.handover = g_run.resumeHandover;
	g.slots = g_run.resumeSlots;
	return true;
}

void FullGameOnLevelShutdown() {
	if (!g_run.active || g_run.leaving) return;  // (the game shuts a level down more than once: the first call counts)
	bool live = g.mode == Mode::Run || g.mode == Mode::LeadIn || g.mode == Mode::CatchUp;
	if (!live || !g.hasRoute || !MapMatches()) return;
	g_run.leaving = true;
	g_run.leavingDelta = g.cursor - g.route.lastTick;
	g_run.leavingTicks = g.cursor - g.route.firstTick;
	g_run.leavingName = g.route.name;
	g_run.resumeCursor = g.cursor;
	g_run.resumeHandover = g.handover;
	g_run.resumeSlots = g.slots;
}

void FullGameOnLevelInit(const char *mapName) {
	if (!g_run.active || !mapName) return;
	bool wasLeaving = g_run.leaving;
	g_run.leaving = false;
	g_run.resume = false;
	// (a restart the trainer itself asked for, prac_retry: the same level again, from its start)
	if (g.mode == Mode::Reloading) return;
	bool sameLevel = g_run.level >= 0 && !_stricmp(g_run.levels[g_run.level].map.c_str(), mapName);
	if (sameLevel && wasLeaving) {
		// The level is back with the attempt under way: a save was loaded, or the person died. The attempt goes on.
		g_run.resume = true;
		return;
	}
	if (sameLevel) return;  // (loaded to begin with, by prac_run itself)
	int next = LevelFor(mapName);
	if (wasLeaving && next >= 0) {
		g_run.played++;
		g_run.totalDelta += g_run.leavingDelta;
		engine::Print("%s: %s (%s). The run so far: %s after %d level%s.\n", g_run.leavingName.c_str(),
		              route::FormatHundredths(route::Hundredths(g_run.leavingTicks)).c_str(), Signed(g_run.leavingDelta).c_str(), Signed(g_run.totalDelta).c_str(),
		              g_run.played, g_run.played == 1 ? "" : "s");
	}
	if (next < 0) {
		engine::Print("The run has no demo of %s: play on, it picks up again at its next level.\n", mapName);
		return;
	}
	if (UseLevel(next)) engine::Print("Level %d of %d: %s.\n", next + 1, static_cast<int>(g_run.levels.size()), g.route.name.c_str());
}

void CmdRun(const sdk::CCommand &args) {
	if (args.ArgC() < 2) {
		engine::Print("prac_run <folder> [level] - play a whole run level after level: the demos of a full-game run, in that folder\n"
		              "  (a path, or a folder under portal2/ or portal2/demos/). [level]: start at that level's number or map.\n"
		              "prac_run off - put the run away\n");
		if (g_run.active) engine::Print("Now: level %d of %d, %s against the run.\n", g_run.level + 1, static_cast<int>(g_run.levels.size()), Signed(g_run.totalDelta).c_str());
		return;
	}
	if (!_stricmp(args.Arg(1), "off")) {
		Stop(true);
		FullGameStop();
		return;
	}
	if (BusyRestoring()) return;
	std::string folder = FolderFor(args.Arg(1));
	if (folder.empty()) {
		engine::Warn("Folder not found: %s\n", args.Arg(1));
		return;
	}
	std::vector<playlist::Level> levels;
	std::string error;
	if (!playlist::Read(folder, levels, error)) {
		engine::Warn("Couldn't read the run: %s.\n", error.c_str());
		return;
	}
	int first = 0;
	if (args.ArgC() >= 3) {
		first = -1;
		int number = atoi(args.Arg(2));
		if (number >= 1 && number <= static_cast<int>(levels.size())) first = number - 1;
		for (int i = 0; first < 0 && i < static_cast<int>(levels.size()); i++)
			if (!_stricmp(levels[i].map.c_str(), args.Arg(2))) first = i;
		if (first < 0) {
			engine::Warn("The run has no level %s (it has %d levels).\n", args.Arg(2), static_cast<int>(levels.size()));
			return;
		}
	}
	// How the first level gets loaded. From the menu: the usual command. From inside a level of the same kind: the
	// game's own change of level (a "map" given there starts the level and drops the player from it a moment in).
	bool coop = levels[first].coop;
	const char *here = engine::MapName();
	bool inLevel = here[0] != '\0', hereCoop = !strncmp(here, "mp_coop_", 8);
	bool hostsPartner = coop && !g_set.partner;  // (a real partner: the person hosts the level as they always do)
	if (inLevel && hereCoop != coop) {
		engine::Warn("This run is %s: leave this level first (disconnect), then prac_run again.\n", coop ? "co-op" : "single player");
		return;
	}
	Stop(false);
	g_run = FullGame{};
	g_run.active = true;
	g_run.levels = std::move(levels);
	if (!UseLevel(LastOfItsLevel(first))) {
		g_run = FullGame{};
		return;
	}
	const playlist::Level &level = g_run.levels[g_run.level];
	engine::Print("A run of %d levels. Starting at level %d, %s.\n", static_cast<int>(g_run.levels.size()), g_run.level + 1, g.route.name.c_str());
	g.mode = Mode::Idle;
	if (inLevel) engine::ExecuteLater("changelevel %s", level.map.c_str());
	else if (hostsPartner) engine::Print("Host %s with your partner as usual: the run starts once you're both in.\n", g.route.name.c_str());
	else engine::ExecuteLater("%s %s", coop ? "ss_map" : "map", level.map.c_str());
}

}  // namespace trainer
