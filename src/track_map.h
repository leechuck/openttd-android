/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

/** @file track_map.h The track a train can reach. */

#ifndef TRACK_MAP_H
#define TRACK_MAP_H

#include <queue>
#include <unordered_map>

#include "map_func.h"
#include "pathfinder/follow_track.hpp"
#include "rail_map.h"
#include "settings_type.h"
#include "station_map.h"
#include "track_func.h"

/** Where a train can be: on a piece of track, going in one direction. */
struct TrackNode {
	TileIndex tile; ///< The tile.
	Trackdir td; ///< The direction.

	auto operator<=>(const TrackNode &) const = default;
	uint64_t Key() const { return static_cast<uint64_t>(this->tile.base()) << 4 | to_underlying(this->td); }
};

/** The next pieces of track. */
struct TrackStepResult {
	TileIndex tile = INVALID_TILE; ///< The next tile.
	TrackdirBits trackdirs{}; ///< Where a train can go there.
	int skipped = 0; ///< Number of tiles before that: of a platform, a tunnel, or a bridge.
	bool is_station = false; ///< Whether these are tiles of a platform.
	DiagDirection dir = DiagDirection::Invalid; ///< The direction.
};

/** Get where the track goes on. */
inline TrackStepResult FollowRails(const TrackNode &node, Owner owner, RailTypes railtypes)
{
	auto follow = [&](auto &&f) -> TrackStepResult {
		if (!f.Follow(node.tile, node.td)) return {};
		return {f.new_tile, f.new_td_bits, f.tiles_skipped, f.is_station, f.exitdir};
	};
	if (_settings_game.pf.forbid_90_deg) return follow(CFollowTrackRailNo90(owner, railtypes));
	return follow(CFollowTrackRail(owner, railtypes));
}

/** All track that can be reached from somewhere, with the shortest way to the next stop of a train. */
class TrackMap {
public:
	static constexpr uint32_t HALF = 7; ///< Length of a piece of track that cuts off a corner.
	static constexpr uint32_t STRAIGHT = 10; ///< Length of a tile along an axis.
	static constexpr size_t MAX_NODES = 30000; ///< Limit for the pieces of track to look at.
	/** What is known about a piece of track. */
	struct Info {
		TrackNode node; ///< The piece of track.
		uint32_t dist = 0; ///< Distance from the beginning.
		uint32_t to_goal = UINT32_MAX; ///< Distance to the goal.
		int32_t from = -1; ///< Where the shortest way comes from.
		bool goal = false; ///< Whether this is a goal.
		bool done = false; ///< Whether it was looked at.
		bool dead_end = false; ///< Whether it does not go on from here.
		std::vector<int32_t> next{}; ///< Where it goes on.
	};

	std::vector<Info> nodes; ///< Everything that was found.
	int32_t goal = -1; ///< The nearest goal.

	/**
	 * Look at all track.
	 * @param start Where to begin.
	 * @param owner Whose track.
	 * @param railtypes Which types of track.
	 * @param signals Whether one-way signals count.
	 * @param is_goal Tells whether to go somewhere.
	 */
	template <class F>
	TrackMap(std::span<const TrackNode> start, Owner owner, RailTypes railtypes, bool signals, F is_goal)
	{
		using Entry = std::pair<uint32_t, int32_t>;
		std::priority_queue<Entry, std::vector<Entry>, std::greater<Entry>> queue;
		for (const TrackNode &node : start) {
			int32_t i = this->Add(node);
			queue.emplace(0, i);
		}
		uint32_t limit = UINT32_MAX;
		while (!queue.empty()) {
			auto [dist, i] = queue.top();
			queue.pop();
			if (this->nodes[i].done || dist != this->nodes[i].dist) continue;
			if (dist > limit) break;
			this->nodes[i].done = true;
			const TrackNode node = this->nodes[i].node;
			if (is_goal(node)) {
				this->nodes[i].goal = true;
				if (this->goal < 0) {
					this->goal = i;
					limit = GetLimit(dist);
				}
				continue;
			}
			TrackStepResult step = FollowRails(node, owner, railtypes);
			if (step.tile == INVALID_TILE || step.trackdirs.None()) {
				this->nodes[i].dead_end = true;
				continue;
			}
			for (Trackdir td : step.trackdirs) {
				if (signals && HasOnewaySignalBlockingTrackdir(step.tile, td)) continue;
				if (this->nodes.size() >= MAX_NODES) return;
				int32_t j = this->Add({step.tile, td});
				uint32_t d = dist + (IsDiagonalTrackdir(td) ? STRAIGHT : HALF) + step.skipped * STRAIGHT;
				this->nodes[i].next.push_back(j);
				if (this->nodes[j].done || (this->nodes[j].from >= 0 && this->nodes[j].dist <= d) || (this->nodes[j].from < 0 && j < static_cast<int32_t>(start.size()))) continue;
				this->nodes[j].dist = d;
				this->nodes[j].from = i;
				queue.emplace(d, j);
			}
		}
		if (this->goal >= 0) this->FindDistancesToGoal();
	}

	/** Get the longest way that is still sensible instead of the shortest one. */
	static uint32_t GetLimit(uint32_t dist) { return dist + dist / 4 + 10 * STRAIGHT; }

	/** Whether a train would go here on its way to the goal. */
	bool IsUseful(int32_t i) const
	{
		const Info &info = this->nodes[i];
		return this->goal >= 0 && info.to_goal != UINT32_MAX && info.dist + info.to_goal <= GetLimit(this->nodes[this->goal].dist);
	}

	/** Get the tiles on the way to a piece of track. */
	std::vector<TileIndex> GetWay(int32_t i) const
	{
		std::vector<TileIndex> way;
		for (; i >= 0; i = this->nodes[i].from) {
			TileIndex tile = this->nodes[i].node.tile;
			way.push_back(tile);
			if (this->nodes[i].from < 0) break;
			/* Fill in tunnels, bridges and platforms. */
			TileIndex previous = this->nodes[this->nodes[i].from].node.tile;
			if (DistanceManhattan(tile, previous) <= 1 || (TileX(tile) != TileX(previous) && TileY(tile) != TileY(previous))) continue;
			TileIndexDiff diff = TileOffsByDiagDir(DiagdirBetweenTiles(tile, previous));
			for (TileIndex t = tile + diff; t != previous; t += diff) way.push_back(t);
		}
		std::ranges::reverse(way);
		return way;
	}

private:
	std::unordered_map<uint64_t, int32_t> index; ///< Where to find a piece of track in #nodes.

	int32_t Add(const TrackNode &node)
	{
		auto [it, is_new] = this->index.emplace(node.Key(), static_cast<int32_t>(this->nodes.size()));
		if (is_new) this->nodes.push_back({node});
		return it->second;
	}

	void FindDistancesToGoal()
	{
		std::vector<std::vector<int32_t>> previous(this->nodes.size());
		using Entry = std::pair<uint32_t, int32_t>;
		std::priority_queue<Entry, std::vector<Entry>, std::greater<Entry>> queue;
		for (int32_t i = 0; i < static_cast<int32_t>(this->nodes.size()); i++) {
			for (int32_t j : this->nodes[i].next) previous[j].push_back(i);
			if (!this->nodes[i].goal) continue;
			this->nodes[i].to_goal = 0;
			queue.emplace(0, i);
		}
		while (!queue.empty()) {
			auto [dist, i] = queue.top();
			queue.pop();
			if (dist != this->nodes[i].to_goal) continue;
			for (int32_t j : previous[i]) {
				uint tiles = DistanceManhattan(this->nodes[i].node.tile, this->nodes[j].node.tile);
				uint32_t d = dist + (tiles > 1 ? tiles * STRAIGHT : IsDiagonalTrackdir(this->nodes[i].node.td) ? STRAIGHT : HALF);
				if (d >= this->nodes[j].to_goal) continue;
				this->nodes[j].to_goal = d;
				queue.emplace(d, j);
			}
		}
	}
};

/** Where a train wants to go. */
struct Goal {
	StationID station = StationID::Invalid(); ///< A station or waypoint.
	TileIndex depot = INVALID_TILE; ///< A depot.

	bool IsValid() const { return this->station != StationID::Invalid() || this->depot != INVALID_TILE; }

	bool operator()(const TrackNode &node) const
	{
		if (this->depot != INVALID_TILE) return node.tile == this->depot;
		return HasStationTileRail(node.tile) && GetStationIndex(node.tile) == this->station;
	}
};

#endif /* TRACK_MAP_H */
