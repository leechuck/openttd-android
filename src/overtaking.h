/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

/** @file overtaking.h Finds places where a second track would let fast trains pass slow ones. */

#ifndef OVERTAKING_H
#define OVERTAKING_H

#include "economy_type.h"
#include "route_planner.h"
#include "track_map.h"
#include "vehicle_type.h"

/** A second track beside a line that is there, for the same direction. */
struct OvertakingPlan {
	PlannedTrack track; ///< What to build. The first piece is the switch where trains choose a track.
	Money price = 0; ///< The price.
	VehicleID fast = VehicleID::Invalid(); ///< The fastest train there.
	VehicleID slow = VehicleID::Invalid(); ///< The slowest train there.
	uint fast_speed = 0; ///< Speed of the fastest train.
	uint slow_speed = 0; ///< Speed of the slowest train.
	uint length = 0; ///< Length in tiles.
	TileIndex middle = INVALID_TILE; ///< A place in the middle.
};

/** Looks for the best place for a second track, in small steps. */
class OvertakingPlanner {
public:
	void Start(bool any_speed = false);
	bool Step(std::chrono::microseconds time);
	/** Get the result, if there is any. */
	const std::optional<OvertakingPlan> &GetPlan() const { return this->plan; }
	/** Get how many places are left to try. */
	size_t GetCandidates() const { return this->candidates.size(); }

private:
	/** Where a second track could be. */
	struct Candidate {
		std::vector<TrackNode> way; ///< The track that is there, from the signal before the switch to the tile behind the other one.
		VehicleID fast; ///< The fastest train.
		VehicleID slow; ///< The slowest train.
		uint fast_speed; ///< Its speed.
		uint slow_speed; ///< Its speed.
		uint train; ///< Length of the longest train, in tiles.
		uint score; ///< How useful it is.
		uint place; ///< The candidates of the same place are alternatives.
	};

	bool any_speed = false; ///< For testing: whether to pretend that some trains are twice as fast.
	std::map<RailType, std::unique_ptr<OwnTrack>> own; ///< The track that is there, for each type.
	std::vector<Candidate> candidates; ///< What to try, the best last.
	std::unique_ptr<GameRouteLand> land; ///< The land for the search.
	std::unique_ptr<RouteSearch> search; ///< The search for the last one of #candidates.
	std::optional<OvertakingPlan> plan; ///< The best one so far.

	void AddPlaces(std::span<const TrackNode> way, const std::vector<std::pair<uint, VehicleID>> &users, uint place);
	bool Begin();
	void Finish(const RouteResult &found);
};

uint GetOvertakingLength(uint fast, uint slow);
void ShowOvertakingWindow(const OvertakingPlan &plan);
void ConsoleOvertaking(bool build, bool any_speed);

#endif /* OVERTAKING_H */
