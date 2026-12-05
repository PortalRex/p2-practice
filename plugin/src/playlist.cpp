#include "playlist.h"

#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <filesystem>

#include "p2demo/demo.h"

namespace fs = std::filesystem;

namespace playlist {
namespace {

using p2demo::Demo;

// SAR numbers the demos of one recording: name.dem, name_2.dem, name_3.dem, ...
struct Numbered {
	std::string stem;  // the name without the number, lower case
	long long number = 1;
	std::string path;
};

Numbered NumberOf(const fs::path &file) {
	Numbered n;
	n.path = file.u8string();
	std::string stem = file.stem().u8string();
	size_t digits = stem.size();
	while (digits > 0 && isdigit(static_cast<unsigned char>(stem[digits - 1])) && stem.size() - digits < 9) digits--;
	if (digits > 0 && digits < stem.size() && stem[digits - 1] == '_') {
		n.number = atoll(stem.c_str() + digits);
		stem.resize(digits - 1);
	}
	for (char &c : stem) c = static_cast<char>(tolower(static_cast<unsigned char>(c)));
	n.stem = stem;
	return n;
}

// Whether a demo begins with its level's own load, not with a save loaded in the middle of it. A level counts its
// ticks from its load, and a save brings the count it was made at back with it: the demo's first tick is then far
// into the level's count. (A demo that doesn't say counts as a fresh level.)
bool StartsWithTheLevel(const Demo &demo) {
	constexpr int kLoadTicks = 300;  // a recording begins within this of its level's load
	return demo.serverTickAtZero == Demo::kNoServerTick || demo.serverTickAtZero < kLoadTicks;
}

bool IsCoop(const std::string &map) { return map.compare(0, 8, "mp_coop_") == 0; }
bool IsHost(const Demo &demo) { return demo.header.server.compare(0, 9, "localhost") == 0; }

// Adds `next`, the same player's next demo of the same level (recorded from a save loaded where `level` ends), to
// the end of `level`: its ticks go on from the level's last. Players, portals and objects are the same things
// where they have the same entity number and kind.
void Append(Demo &level, const Demo &next) {
	const int shift = level.lastTick + 1 - std::max(0, next.firstTick);
	for (auto item : next.views) {
		item.tick += shift;
		level.views.push_back(item);
	}
	for (auto item : next.userCmds) {
		item.tick += shift;
		level.userCmds.push_back(item);
	}
	for (auto item : next.consoleCmds) {
		item.tick += shift;
		level.consoleCmds.push_back(item);
	}
	for (auto item : next.sarPortals) {
		item.tick += shift;
		level.sarPortals.push_back(item);
	}
	for (auto item : next.sarEntityInputs) {
		item.tick += shift;
		level.sarEntityInputs.push_back(item);
	}
	for (auto item : next.sarFlags) {
		item.tick += shift;
		level.sarFlags.push_back(item);
	}
	for (auto item : next.sarSpeedruns) {
		item.tick += shift;
		level.sarSpeedruns.push_back(item);
	}
	for (auto item : next.sarTimescales) {
		item.tick += shift;
		level.sarTimescales.push_back(item);
	}
	for (auto item : next.portalShots) {
		item.tick += shift;
		level.portalShots.push_back(item);
	}
	for (auto item : next.pings) {
		item.tick += shift;
		level.pings.push_back(item);
	}
	for (const auto &track : next.players) {
		auto same = std::find_if(level.players.begin(), level.players.end(), [&](const p2demo::PlayerTrack &t) { return t.entIndex == track.entIndex; });
		if (same == level.players.end()) {
			level.players.push_back(track);
			same = level.players.end() - 1;
			same->keys.clear();
		}
		same->challenge = same->challenge || track.challenge;
		for (auto key : track.keys) {
			key.tick += shift;
			same->keys.push_back(key);
		}
	}
	for (const auto &track : next.portals) {
		auto same = std::find_if(level.portals.begin(), level.portals.end(),
		                         [&](const p2demo::PortalTrack &t) { return t.entIndex == track.entIndex && t.isPortal2 == track.isPortal2; });
		if (same == level.portals.end()) {
			level.portals.push_back(track);
			same = level.portals.end() - 1;
			same->keys.clear();
		}
		for (auto key : track.keys) {
			key.tick += shift;
			same->keys.push_back(key);
		}
	}
	for (const auto &track : next.movers) {
		auto same = std::find_if(level.movers.begin(), level.movers.end(), [&](const p2demo::MoverTrack &t) {
			return t.entIndex == track.entIndex && t.className == track.className && t.model == track.model;
		});
		if (same == level.movers.end()) {
			level.movers.push_back(track);
			same = level.movers.end() - 1;
			same->keys.clear();
		}
		for (auto key : track.keys) {
			key.tick += shift;
			same->keys.push_back(key);
		}
	}
	level.lastTick = next.lastTick + shift;
	level.hasSarData = level.hasSarData || next.hasSarData;
	level.entitiesDecoded = level.entitiesDecoded && next.entitiesDecoded;
	for (const std::string &warning : next.warnings) level.warnings.push_back(warning);
}

// One player's demos of a level as one demo
bool Join(const std::vector<std::string> &files, Demo &out, std::string &error) {
	for (size_t i = 0; i < files.size(); i++) {
		Demo demo;
		std::string problem;
		if (!p2demo::ParseFile(files[i].c_str(), demo, problem)) {
			error = files[i] + ": " + problem;
			return false;
		}
		if (i == 0) out = std::move(demo);
		else if (demo.header.map == out.header.map) Append(out, demo);
	}
	return !files.empty();
}

}  // namespace

bool Read(const std::string &folder, std::vector<Level> &levels, std::string &error) {
	levels.clear();
	std::vector<Numbered> files;
	std::error_code ec;
	for (fs::directory_iterator it(fs::u8path(folder), fs::directory_options::skip_permission_denied, ec), end; !ec && it != end; it.increment(ec)) {
		std::error_code e2;
		if (!it->is_regular_file(e2)) continue;
		std::string extension = it->path().extension().u8string();
		for (char &c : extension) c = static_cast<char>(tolower(static_cast<unsigned char>(c)));
		if (extension == ".dem") files.push_back(NumberOf(it->path()));
	}
	if (files.empty()) {
		error = "no demos in " + folder;
		return false;
	}
	std::stable_sort(files.begin(), files.end(), [](const Numbered &a, const Numbered &b) { return a.stem != b.stem ? a.stem < b.stem : a.number < b.number; });

	// Each player's demos in turn (a folder may hold both players' of a co-op run): a level begins with a demo
	// that starts with the level's load; one recorded from a save goes with the level before it
	struct Visit {
		Level level;
		bool host = true;
		std::string player;
	};
	std::vector<Visit> visits;
	for (const Numbered &file : files) {
		Demo demo;
		std::string problem;
		if (!route::ReadForList(file.path.c_str(), demo, problem) || demo.header.map.empty()) continue;
		Visit *last = nullptr;
		for (Visit &visit : visits)
			if (visit.player == demo.header.client) last = &visit;  // (this player's latest)
		if (last && last->level.map == demo.header.map && !StartsWithTheLevel(demo)) {
			last->level.files.push_back(file.path);
			continue;
		}
		Visit visit;
		visit.level.map = demo.header.map;
		visit.level.coop = IsCoop(demo.header.map);
		visit.level.files.push_back(file.path);
		visit.host = IsHost(demo);
		visit.player = demo.header.client;
		visits.push_back(std::move(visit));
	}
	// Co-op: the client's visit of a level goes with the host's (the n-th of that map with the n-th)
	for (Visit &visit : visits) {
		if (!visit.level.coop || visit.host) continue;
		size_t nth = 0;
		for (const Visit &other : visits)
			if (&other != &visit && !other.host && other.level.map == visit.level.map && &other < &visit) nth++;
		size_t seen = 0;
		for (Visit &host : visits) {
			if (!host.host || host.level.map != visit.level.map) continue;
			if (seen++ != nth) continue;
			host.level.partnerFiles = visit.level.files;
			visit.level.files.clear();
			break;
		}
	}
	for (Visit &visit : visits)
		if (!visit.level.files.empty()) levels.push_back(std::move(visit.level));
	if (levels.empty()) {
		error = "none of the demos in " + folder + " could be read";
		return false;
	}
	return true;
}

bool Load(const Level &level, route::Route &out, std::string &error) {
	// (a level with one demo a player is an ordinary run: the usual way in, board time in the name and all)
	if (level.files.size() == 1 && level.partnerFiles.size() <= 1) {
		std::vector<std::string> paths = level.files;
		if (!level.partnerFiles.empty()) paths.push_back(level.partnerFiles[0]);
		return route::Load(paths, out, error);
	}
	Demo own, partner;
	if (!Join(level.files, own, error)) return false;
	bool withPartner = !level.partnerFiles.empty() && Join(level.partnerFiles, partner, error);
	if (!route::Build(own, withPartner ? &partner : nullptr, out, error)) return false;
	out.files = level.files;
	out.files.insert(out.files.end(), level.partnerFiles.begin(), level.partnerFiles.end());
	if (level.files.size() > 1)
		out.notes.push_back("This level is " + std::to_string(level.files.size()) + " demos joined: the run loaded a save " +
		                    std::to_string(level.files.size() - 1) + (level.files.size() == 2 ? " time" : " times") + " in it.");
	return true;
}

}  // namespace playlist
