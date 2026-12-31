/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

/** @file rail_design.cpp Test whether trains can use the ready-made layouts. */

#include "../stdafx.h"

#include "../3rdparty/catch2/catch.hpp"

#include "../rail_design.h"
#include "../direction_func.h"
#include "../track_func.h"

#include "../safeguards.h"

using Position = std::tuple<int, int, DiagDirection>; ///< Tile, and the direction in which a train is about to leave it.

static constexpr std::pair<int, int> OFFSET[] = {{-1, 0}, {0, 1}, {1, 0}, {0, -1}};

/** Whether a train may use the track in the given direction. */
static bool MayPass(const RailDesignTile &tile, Trackdir td)
{
	for (const auto &s : tile.signals) {
		if (s.type == SignalType::PathOneWay && s.trackdir == ReverseTrackdir(td)) return false;
	}
	return true;
}

/** Find all positions which a train can reach without turning around. */
static std::set<Position> Explore(const RailDesign &design, Position start, bool stop_at_platform)
{
	std::set<Position> seen;
	std::vector<std::pair<Position, Trackdir>> todo{{start, Trackdir::Invalid}};
	std::set<std::pair<Position, Trackdir>> done;
	while (!todo.empty()) {
		auto cur = todo.back();
		todo.pop_back();
		if (!done.insert(cur).second) continue;
		auto [x, y, dir] = cur.first;
		seen.insert(cur.first);

		auto [dx, dy] = OFFSET[to_underlying(dir)];
		const RailDesignTile *here = design.Find(x, y);
		const RailDesignTile *next = here != nullptr ? design.FindNext(*here, dir) : design.Find(x + dx, y + dy);
		if (next == nullptr || next->depot != DiagDirection::Invalid) continue;

		TrackdirBits options = DiagdirReachesTrackdirs(dir) & TrackBitsToTrackdirBits(next->tracks);
		if (cur.second != Trackdir::Invalid) options.Reset(TrackdirCrossesTrackdirs(cur.second)); // No 90 degree turns.
		for (Trackdir td : options) {
			if (!MayPass(*next, td)) continue;
			Position pos{next->x, next->y, TrackdirToExitdir(td)};
			if (next->platform && stop_at_platform) {
				seen.insert(pos);
				/* Go on to the end of the platform, but no further. */
				auto [px, py] = OFFSET[to_underlying(TrackdirToExitdir(td))];
				const RailDesignTile *after = design.Find(next->x + px, next->y + py);
				if (after == nullptr || !after->platform) continue;
			}
			todo.push_back({pos, td});
		}
	}
	return seen;
}

/** Get all combinations of choices. */
static std::vector<RailDesignSpec> GetSpecs()
{
	std::vector<RailDesignSpec> specs;
	for (uint8_t type = 0; type < to_underlying(RailDesignType::End); type++) {
		for (uint8_t tracks = 1; tracks <= 6; tracks++) {
			for (uint8_t length : {1, 2, 5}) {
				for (uint8_t rotation = 0; rotation < 4; rotation++) {
					for (bool flipped : {false, true}) {
						specs.push_back({static_cast<RailDesignType>(type), tracks, length, rotation, flipped});
					}
				}
			}
		}
	}
	return specs;
}

TEST_CASE("RailDesign - tracks connect, and signals are possible")
{
	for (const RailDesignSpec &spec : GetSpecs()) {
		CAPTURE(to_underlying(spec.type), spec.tracks, spec.length, spec.rotation, spec.flipped);
		RailDesign design = GetRailDesign(spec);

		size_t loose = 0;
		for (const RailDesignTile &t : design.tiles) {
			REQUIRE(IsInsideMM(t.x, 0, design.width));
			REQUIRE(IsInsideMM(t.y, 0, design.height));
			if (t.depot != DiagDirection::Invalid) continue;
			REQUIRE(t.tracks.Any());
			/* The game does not allow signals on crossing tracks, nor both on one tile here. */
			if (!t.signals.empty()) {
				REQUIRE(t.tracks.Count() == 1);
				REQUIRE(t.signals.size() == 1);
			}
			if (t.platform) REQUIRE((t.tracks == TrackBits{Track::X} || t.tracks == TrackBits{Track::Y}));

			for (DiagDirection side : {DiagDirection::NE, DiagDirection::SE, DiagDirection::SW, DiagDirection::NW}) {
				if (!t.tracks.Any(DiagdirReachesTracks(ReverseDiagDir(side)))) continue;
				const RailDesignTile *n = design.FindNext(t, side);
				if (n == nullptr) {
					if (!t.platform) loose++;
				} else if (n->depot != DiagDirection::Invalid) {
					REQUIRE(n->depot == ReverseDiagDir(side));
				} else {
					REQUIRE(n->tracks.Any(DiagdirReachesTracks(side)));
					/* Nothing runs into the side of a bridge. */
					if (n->bridge != DiagDirection::Invalid) REQUIRE(DiagDirToAxis(side) == DiagDirToAxis(n->bridge));
				}
			}
		}
		REQUIRE(loose == design.ports.size());

		static constexpr size_t expected[] = {2, 2, 2, 4, 2, 6, 2, 2, 2, 2, 2, 2, 2, 2, 2, 4};
		REQUIRE(design.ports.size() == expected[to_underlying(spec.type)]);
	}
}

TEST_CASE("RailDesign - platforms form one rectangle of the wanted size")
{
	for (const RailDesignSpec &spec : GetSpecs()) {
		if (!spec.IsStation()) continue;
		CAPTURE(to_underlying(spec.type), spec.tracks, spec.length, spec.rotation, spec.flipped);
		RailDesign design = GetRailDesign(spec);
		int x1 = INT_MAX, y1 = INT_MAX, x2 = 0, y2 = 0, count = 0;
		for (const RailDesignTile &t : design.tiles) {
			if (!t.platform) continue;
			x1 = std::min(x1, t.x); y1 = std::min(y1, t.y);
			x2 = std::max(x2, t.x); y2 = std::max(y2, t.y);
			count++;
		}
		int tracks = spec.GetTracks() * (spec.type == RailDesignType::DriveThrough ? 2 : 1);
		REQUIRE(count == tracks * spec.length);
		REQUIRE((x2 - x1 + 1) * (y2 - y1 + 1) == count);
		REQUIRE((spec.rotation % 2 == 0 ? x2 - x1 : y2 - y1) + 1 == spec.length);
	}
}

TEST_CASE("RailDesign - trains reach the platforms and get away again")
{
	for (const RailDesignSpec &spec : GetSpecs()) {
		if (!spec.IsStation()) continue;
		CAPTURE(to_underlying(spec.type), spec.tracks, spec.length, spec.rotation, spec.flipped);
		RailDesign design = GetRailDesign(spec);

		std::set<std::pair<int, int>> reached;
		for (const RailDesignPort &port : design.ports) {
			if (!port.entrance) continue;
			auto [dx, dy] = OFFSET[to_underlying(port.side)];
			std::set<std::pair<int, int>> platforms;
			for (auto [x, y, dir] : Explore(design, {port.x + dx, port.y + dy, ReverseDiagDir(port.side)}, true)) {
				const RailDesignTile *t = design.Find(x, y);
				if (t != nullptr && t->platform) platforms.emplace(x, y);
			}
			/* Each entrance leads to all platforms of its direction. */
			REQUIRE(platforms.size() == static_cast<size_t>(spec.GetTracks() * spec.length));
			reached.insert(platforms.begin(), platforms.end());
		}

		for (const RailDesignTile &t : design.tiles) {
			if (!t.platform) continue;
			REQUIRE(reached.contains({t.x, t.y}));

			/* Trains may turn around in a platform. */
			bool leaves = false;
			for (Trackdir td : TrackBitsToTrackdirBits(t.tracks)) {
				auto seen = Explore(design, {t.x, t.y, TrackdirToExitdir(td)}, false);
				for (const RailDesignPort &port : design.ports) {
					if (port.exit && seen.contains({port.x, port.y, port.side})) leaves = true;
				}
			}
			REQUIRE(leaves);
		}
	}
}

TEST_CASE("RailDesign - a platform beside the line does not block it")
{
	for (const RailDesignSpec &spec : GetSpecs()) {
		if (spec.type != RailDesignType::SidePlatform) continue;
		CAPTURE(spec.length, spec.rotation, spec.flipped);
		RailDesign design = GetRailDesign(spec);
		REQUIRE(std::ranges::count_if(design.tiles, &RailDesignTile::platform) == spec.length);

		/* The same without the platform, as if there is a train. */
		RailDesign occupied = design;
		std::erase_if(occupied.tiles, [](const RailDesignTile &t) { return t.platform; });

		for (const RailDesignPort &port : design.ports) {
			REQUIRE(port.entrance);
			REQUIRE(port.exit);
			auto [dx, dy] = OFFSET[to_underlying(port.side)];
			Position start{port.x + dx, port.y + dy, ReverseDiagDir(port.side)};
			auto seen = Explore(design, start, true), passing = Explore(occupied, start, true);
			REQUIRE(std::ranges::count_if(design.tiles, [&](const RailDesignTile &t) {
				return t.platform && std::ranges::any_of(seen, [&t](const Position &p) { return std::get<0>(p) == t.x && std::get<1>(p) == t.y; });
			}) == spec.length);
			for (const RailDesignPort &exit : design.ports) {
				if (exit.side == port.side) continue;
				REQUIRE(passing.contains({exit.x, exit.y, exit.side}));
				/* A train that has loaded can go to both sides. */
				for (const RailDesignTile &t : design.tiles) {
					if (!t.platform) continue;
					REQUIRE(Explore(design, {t.x, t.y, exit.side}, false).contains({exit.x, exit.y, exit.side}));
				}
			}
		}
	}
}

TEST_CASE("RailDesign - the junction connects all directions")
{
	for (const RailDesignSpec &spec : GetSpecs()) {
		if (spec.type != RailDesignType::Junction) continue;
		RailDesign design = GetRailDesign(spec);
		for (const RailDesignPort &port : design.ports) {
			REQUIRE(port.entrance != port.exit);
			if (!port.entrance) continue;
			auto [dx, dy] = OFFSET[to_underlying(port.side)];
			auto seen = Explore(design, {port.x + dx, port.y + dy, ReverseDiagDir(port.side)}, false);
			int exits = 0;
			for (const RailDesignPort &exit : design.ports) {
				if (!exit.exit || !seen.contains({exit.x, exit.y, exit.side})) continue;
				REQUIRE(exit.side != port.side);
				exits++;
			}
			REQUIRE(exits == 2);
		}
	}
}

TEST_CASE("RailDesign - a line can end at a station")
{
	for (const RailDesignSpec &spec : GetSpecs()) {
		if (!spec.IsRouteEnd()) continue;
		CAPTURE(to_underlying(spec.type), spec.tracks, spec.length, spec.rotation, spec.flipped);
		RailDesign design = GetRailDesign(spec);
		REQUIRE(design.ports.size() == 2);
		REQUIRE(design.ports[0].entrance != design.ports[1].entrance);
		REQUIRE(design.ports[0].exit != design.ports[1].exit);
		REQUIRE(design.ports[0].entrance != design.ports[0].exit);
		for (const RailDesignPort &port : design.ports) REQUIRE(design.GetPlatformDistance(port) >= 2);
	}
}

TEST_CASE("RailDesign - bridges only go over track that crosses them")
{
	size_t bridges = 0;
	for (const RailDesignSpec &spec : GetSpecs()) {
		CAPTURE(to_underlying(spec.type), spec.tracks, spec.length, spec.rotation, spec.flipped);
		RailDesign design = GetRailDesign(spec);
		size_t ends = std::ranges::count_if(design.tiles, [](const RailDesignTile &t) { return t.bridge != DiagDirection::Invalid; });
		REQUIRE(ends == 2 * design.bridges.size());
		for (const RailDesignBridge &b : design.bridges) {
			bridges++;
			REQUIRE(b.GetLength() == (spec.IsFixed() ? 2 : 1));
			const bool along_x = b.y1 == b.y2;
			const RailDesignTile *end = design.Find(b.x1, b.y1);
			REQUIRE(end->tracks.Count() == 1);
			REQUIRE(end->signals.empty());
			for (int i = 1; i <= static_cast<int>(b.GetLength()); i++) {
				const RailDesignTile *under = design.Find(b.x1 + (along_x ? i : 0), b.y1 + (along_x ? 0 : i));
				REQUIRE(under != nullptr);
				REQUIRE(under->bridge == DiagDirection::Invalid);
				REQUIRE(under->signals.empty());
				REQUIRE(!under->platform);
				REQUIRE(!under->tracks.Test(along_x ? Track::X : Track::Y));
				if (!spec.IsFixed()) REQUIRE(under->tracks == TrackBits{along_x ? Track::Y : Track::X});
			}
		}
	}
	REQUIRE(bridges > 0);
}

TEST_CASE("RailDesign - every platform of the largest stations leads to every exit")
{
	for (RailDesignType type : {RailDesignType::GiantTerminus, RailDesignType::CompactTerminus, RailDesignType::TwoWayRoRo}) {
		RailDesignSpec spec{type, 3, 4, 0, false};
		REQUIRE(spec.GetTracks() == 12);
		REQUIRE(!spec.HasTracks());
		REQUIRE(!spec.ChangeTracks(1));
		RailDesign design = GetRailDesign(spec);
		REQUIRE(design.ports.size() == (type == RailDesignType::TwoWayRoRo ? 4 : 2));
		for (const RailDesignPort &port : design.ports) {
			if (!port.exit) continue;
			/* Every platform can be left by each of the exits. */
			for (const RailDesignTile &t : design.tiles) {
				if (!t.platform) continue;
				bool leaves = false;
				for (Trackdir td : TrackBitsToTrackdirBits(t.tracks)) {
					leaves |= Explore(design, {t.x, t.y, TrackdirToExitdir(td)}, false).contains({port.x, port.y, port.side});
				}
				REQUIRE(leaves);
			}
		}
	}
}

TEST_CASE("RailDesign - number of platforms")
{
	RailDesignSpec spec{RailDesignType::LargeTerminus, 5, 4, 0, false};
	REQUIRE(spec.GetTracks() == 6);
	REQUIRE(spec.ChangeTracks(1));
	REQUIRE(spec.tracks == 8);
	REQUIRE(!spec.ChangeTracks(1));
	spec.type = RailDesignType::TerminusBridge;
	REQUIRE(spec.GetTracks() == 2);
	REQUIRE(!spec.ChangeTracks(-1));
	spec = {RailDesignType::RoRo, 1, 4, 0, false};
	REQUIRE(!spec.ChangeTracks(-1));
	REQUIRE(spec.ChangeTracks(1));
	REQUIRE(spec.tracks == 2);
}
