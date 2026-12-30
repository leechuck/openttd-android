/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

/** @file train_planner.h Finds out which trains would be worthwhile on the track of the player. */

#ifndef TRAIN_PLANNER_H
#define TRAIN_PLANNER_H

#include <chrono>

#include "cargo_type.h"
#include "command_type.h"
#include "engine_type.h"
#include "industry_type.h"
#include "rail_design.h"
#include "rail_type.h"
#include "station_type.h"
#include "strings_type.h"
#include "tile_type.h"
#include "town_type.h"
#include "track_type.h"
#include "train_estimate.h"

/** What the player wants. */
enum class PlanStyle : uint8_t {
	Profit, ///< Highest profit per year.
	Cheapest, ///< Lowest price that still makes a profit.
	Fastest, ///< Shortest travel time that still makes a profit.
	End,
};

/** A place for trains to stop, which may still have to be built. */
struct PlannedStop {
	/** What has to be built. */
	enum class Kind : uint8_t {
		Existing, ///< Nothing, there is a station.
		LineEnd, ///< Platform at the end of the track.
		Siding, ///< Platform beside the track.
		OnLine, ///< Platform on the track itself.
		Head, ///< Several platforms with a crossover at the end of a line with two tracks.
	};

	Kind kind = Kind::Existing; ///< What has to be built.
	StationID station = StationID::Invalid(); ///< The station, if there is one already.
	TileIndex tile = INVALID_TILE; ///< Northern tile of the platform, or the sign of an existing station.
	Axis axis = Axis::X; ///< Direction of the platform.
	uint8_t length = 0; ///< Length of the platform.
	uint8_t tracks = 1; ///< Number of new platforms beside each other.
	TileIndex design_tile = INVALID_TILE; ///< Northern corner of the layout for #Kind::Siding and #Kind::Head.
	RailDesignSpec design{}; ///< The layout for #Kind::Siding and #Kind::Head.
	Money cost = 0; ///< Price of building it.
	IndustryID industry = IndustryID::Invalid(); ///< The industry it is for, if any.
	TownID town = TownID::Invalid(); ///< The town it is in, if any.

	/** Whether it is a new platform directly beside those of a station that exists. */
	bool IsExtension() const { return this->kind == Kind::LineEnd && this->station != StationID::Invalid(); }
};

/** A depot, which may still have to be built. */
struct PlannedDepot {
	TileIndex tile = INVALID_TILE; ///< The depot.
	TileIndex track = INVALID_TILE; ///< The track to connect it to, if it has to be built.
	DiagDirection dir = DiagDirection::Invalid; ///< Exit of the depot.
	Money cost = 0; ///< Price of building it.
	bool straight = false; ///< Connect it with straight track only, because the line has a diagonal piece there.

	bool IsNew() const { return this->track != INVALID_TILE; }
};

/** A complete suggestion. */
struct TrainPlan {
	CargoType cargo = INVALID_CARGO; ///< What to carry.
	bool both_ways = false; ///< Whether there is cargo for the way back.
	bool full_load = false; ///< Whether to wait for a full load.
	PlannedStop from; ///< Where to load.
	PlannedStop to; ///< Where to unload.
	PlannedDepot depot; ///< Where to buy the train.
	RailType railtype = INVALID_RAILTYPE; ///< Type of the track.
	EngineID engine = EngineID::Invalid(); ///< The engine.
	EngineID wagon = EngineID::Invalid(); ///< The wagons.
	uint8_t wagons = 0; ///< Number of wagons.
	uint8_t max_wagons = 0; ///< Number of wagons that fit.
	uint8_t trains = 1; ///< Number of trains.
	uint8_t max_trains = 1; ///< Number of trains that fit on the line.
	Money train_price = 0; ///< Price of all trains.
	Money price = 0; ///< Price of everything.
	Money profit = 0; ///< Expected profit per year, after setting aside money for a new train and for what is built.
	Money yearly = 0; ///< Expected profit per year as the game shows it, for all trains.
	uint amount = 0; ///< Cargo per month that is waiting for a train.
	uint distance = 0; ///< Distance in tiles.
	uint32_t ticks = 0; ///< Time for going there.
	int64_t order_value = 0; ///< For sorting; high is good.
	size_t route = 0; ///< The route within the planner.
};

/** Something a train passes: a piece of track, or the end of a tunnel or bridge. */
struct WayPiece {
	Direction direction; ///< Direction of the train.
	int8_t climb; ///< 1 for uphill, -1 for downhill.
	uint16_t max_speed; ///< Speed limit, 0 for none.
	uint8_t curve_speed; ///< How much faster curves are than on normal rail.
	uint inside; ///< Number of tiles in the tunnel or on the bridge that follow.
};

/** A line that is not built yet. */
struct PlannedLine {
	RailType railtype = INVALID_RAILTYPE; ///< Type of the track.
	PlannedStop from; ///< Where to load.
	PlannedStop to; ///< Where to unload.
	PlannedDepot depot; ///< The depot.
	CargoTypes cargoes{}; ///< What it is for.
	std::vector<RouteStep> there; ///< The way there.
	std::vector<RouteStep> back; ///< The way back.
	std::vector<TileIndex> tiles; ///< To show it.
	Money cost = 0; ///< Price of the track, without stations and depot.
	std::vector<uint32_t> others; ///< For trains that use a part of it already: how long each of them needs for its orders.
	uint free_places = UINT8_MAX; ///< How many trains can be added to those.
	uint32_t wait = 0; ///< How long a train waits for others on each trip.
	bool single = false; ///< Whether there is only room for one new train, although #gap is set.
	uint gap = 0; ///< For a line with a track for each direction: the longest distance between signals. Otherwise 0.
	uint passing = 0; ///< Number of places where trains pass each other, for a line with one track.
	uint section = 0; ///< For such a line: the longest distance between these places, in tiles.
	uint end_section = 0; ///< The same, but only next to the stations.
	uint shared_gap = 0; ///< The same, but only where trains of other lines go as well.
	uint shared_percent = 80; ///< How much of the possible number of trains there may be on that part.
	uint8_t trains = 1; ///< Number of trains.
};

/** The parts of a plan the player can choose differently. */
enum class PlanPart : uint8_t { Engine, From, To };

/** Looks for worthwhile trains. This takes some time, so it is done in small steps. */
class TrainPlanner {
public:
	static constexpr uint MIN_DISTANCE = 20; ///< Shorter trips do not pay.
	static constexpr size_t MAX_ROUTES = 40; ///< Number of routes that are examined closely.
	static constexpr size_t MAX_PLANS = 15; ///< Number of suggestions.
	static constexpr uint8_t NEW_LENGTH = 5; ///< Wanted length of new platforms.
	static constexpr uint8_t MIN_NEW_LENGTH = 3; ///< Shortest useful platform.
	static constexpr uint GOOD_RATING = 60; ///< Rating in percent that is reached with decent service.

	TrainPlanner();
	~TrainPlanner();

	void Start(PlanStyle style, TileIndex track = INVALID_TILE);
	void SetStyle(PlanStyle style);
	bool PlanLine(const PlannedLine &line, PlanStyle style);
	bool Step(std::chrono::microseconds time);

	bool IsReady() const;
	std::span<const TrainPlan> GetPlans() const { return this->plans; }
	StringID GetProblem() const { return this->problem; }

	std::vector<TrainPlan> GetAlternatives(const TrainPlan &plan, PlanPart part) const;
	bool ChangeWagons(TrainPlan &plan, uint8_t wagons) const;
	std::vector<TileIndex> GetWay(const TrainPlan &plan) const;
	std::string Describe(const TrainPlan &plan) const;

private:
	struct Data;
	std::unique_ptr<Data> data; ///< Everything found so far.
	std::vector<TrainPlan> plans; ///< The suggestions, best first.
	StringID problem{}; ///< Why there is no suggestion.
	PlanStyle style = PlanStyle::Profit; ///< What the player wants.

	void MakePlans();
};

std::vector<RouteStep> MakeRouteSteps(std::span<const WayPiece> pieces);

/** The trains that use a station. */
struct StationTrains {
	uint waiting = 0; ///< Those that wait for a full load.
	uint passing = 0; ///< The others.
};

StationTrains CountStationTrains(StationID station);
CommandCost CheckPlannedStop(const PlannedStop &stop, RailType railtype);
TileArea GetPlatformArea(const PlannedStop &stop);
CommandCost CheckPlannedDepot(const PlannedDepot &depot, RailType railtype);
TrackBits GetDepotTracks(const PlannedDepot &depot);

#endif /* TRAIN_PLANNER_H */
