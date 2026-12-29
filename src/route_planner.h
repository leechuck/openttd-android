/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

/** @file route_planner.h Plans new railway lines between two places. */

#ifndef ROUTE_PLANNER_H
#define ROUTE_PLANNER_H

#include "bridge.h"
#include "rail_type.h"
#include "route_search.h"
#include "tile_type.h"
#include "train_planner.h"

/**
 * The land of the game, for the local company. Asks the regular commands, and remembers the answers,
 * so it should not be kept while the game goes on for long.
 */
class GameRouteLand : public RouteLand {
public:
	GameRouteLand(RailType railtype, uint wanted_speed);

	uint GetWidth() const override;
	uint GetHeight() const override;
	uint32_t GetFlatPrice() const override;
	std::optional<uint32_t> GetTrackPrice(uint32_t cell, Track track) override;
	int GetEdgeHeight(uint32_t cell, DiagDirection side) override;
	std::span<const RouteSpan> GetBridges(uint32_t cell, DiagDirection dir) override;
	std::optional<RouteSpan> GetTunnel(uint32_t cell, DiagDirection dir) override;

	std::optional<BridgeType> GetBridgeType(uint length) const;

private:
	static constexpr uint PAGE_SIZE = 1024; ///< Number of tiles in a row that are kept together.
	static constexpr uint MAX_BRIDGE_ENDS = 3; ///< Number of bridges from one tile that are considered.
	static constexpr uint32_t UNKNOWN = 0; ///< Not asked yet.
	static constexpr uint32_t IMPOSSIBLE = UINT32_MAX; ///< Can't be built.
	using Page = std::array<std::array<uint32_t, 6>, PAGE_SIZE>; ///< Prices for each track.

	RailType railtype; ///< What to build.
	uint wanted_speed; ///< Bridges should allow this speed if possible.
	std::vector<std::unique_ptr<Page>> prices; ///< Prices of track.
	std::unordered_map<uint32_t, std::vector<RouteSpan>> bridges; ///< Bridges for tile and direction.
	std::unordered_map<uint32_t, std::optional<RouteSpan>> tunnels; ///< Tunnels for tile and direction.
};

/** The track of a new line. */
struct PlannedTrack {
	RailType railtype = INVALID_RAILTYPE; ///< Type of the track.
	std::vector<RoutePiece> pieces; ///< Everything between the platforms.
	std::vector<BridgeType> bridges; ///< The type of bridge for each piece, only used for bridges.
};

/** A new line with its train. */
struct RoutePlan {
	PlannedTrack track; ///< The track.
	std::vector<TrainPlan> trains; ///< The train for each possible cargo, best first. The price includes everything.
	uint32_t length = 0; ///< Length in 1/100 of a tile.
};

/** Plans a new line between two places, in small steps. */
class RoutePlanner {
public:
	static constexpr size_t MAX_PLATFORMS = 12; ///< Number of possible platforms for each place.
	static constexpr uint8_t LENGTH = 5; ///< Wanted length of platforms.
	static constexpr uint8_t MIN_LENGTH = 3; ///< Shortest useful platform.

	void Start(TileIndex from, TileIndex to, RouteWeights weights, std::vector<uint32_t> pins = {});
	void Change(RouteWeights weights, std::vector<uint32_t> pins);
	bool Step(std::chrono::microseconds time);
	static TileIndex FindPlace(TileIndex tile, bool load);
	static std::map<TileIndex, bool> GetMatchingPlaces(TileIndex from);

	/** Get the plan, if there is one. */
	const std::optional<RoutePlan> &GetPlan() const { return this->plan; }
	/** Get the trains that are possible, to change them. Only when there is a plan. */
	const TrainPlanner &GetTrains() const { return *this->trains; }
	/** Get why there is no plan. */
	StringID GetProblem() const { return this->problem; }

private:
	/** Something the player can choose. */
	struct Place {
		IndustryID industry = IndustryID::Invalid(); ///< The industry, if it is one.
		TownID town = TownID::Invalid(); ///< The town, if it is one.
		TileArea area; ///< Where it is.
		CargoTypes cargoes{}; ///< What is produced or accepted.
	};

	Place places[2]; ///< Where to load and unload.
	CargoTypes cargoes{}; ///< What can be carried.
	RouteWeights weights; ///< What is important.
	std::vector<uint32_t> pins; ///< Where the line has to go through.
	RailType railtype = INVALID_RAILTYPE; ///< Type of the track.
	std::unique_ptr<GameRouteLand> land; ///< The land.
	std::vector<PlannedStop> platforms[2]; ///< Possible platforms.
	std::unique_ptr<RouteSearch> search; ///< The search, while it is going on.
	size_t attempt = 0; ///< Which of the searches it is; see #CHEAP_WEIGHTS.
	std::optional<RoutePlan> plan; ///< The result.
	std::unique_ptr<TrainPlanner> trains; ///< The possible trains.
	StringID problem{}; ///< Why there is no result.

	static Place GetPlace(TileIndex tile, bool load);
	bool ChooseRailType();
	void FindPlatforms(size_t index);
	void StartSearch(RouteWeights weights);
	bool IsOnlyCheap() const { return this->weights.cheapest > 0 && this->weights.shortest == 0 && this->weights.fastest == 0; }
	void Finish();
	PlannedDepot FindDepot(const PlannedTrack &track) const;
	PlanStyle GetStyle() const;
};

CommandCost CheckPlannedTrack(const PlannedTrack &track);
bool IsPlannedTrackBuilt(const PlannedTrack &track);

void ConsoleFindRoute(TileIndex from, TileIndex to, RouteWeights weights);

#endif /* ROUTE_PLANNER_H */
