// A whole run as a list of levels: the demos of a full-game run, in the order they were recorded, put together
// level by level. A run that saved and loaded has several demos of one level, one per load; they are joined into
// that level's one run. Engine-independent, like route.h.
#pragma once

#include <string>
#include <vector>

#include "route.h"

namespace playlist {

// One visit of a level: from its load to the next level's
struct Level {
	std::string map;
	std::vector<std::string> files;         // the demos of it in order: from the level's load, then after each load of a save
	std::vector<std::string> partnerFiles;  // co-op: the other player's demos of the same visit
	bool coop = false;
};

// The demos of `folder` (not of its subfolders) as a run: in the order of the numbers SAR ends their names with
// (name, name_2, name_3, ...), a level beginning with each demo that starts with the level's own load. False with
// `error` when there is nothing to play.
bool Read(const std::string &folder, std::vector<Level> &levels, std::string &error);

// A level's demos as one route
bool Load(const Level &level, route::Route &out, std::string &error);

}  // namespace playlist
