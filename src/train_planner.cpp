/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

/**
 * @file train_planner.cpp Finds out which trains would be worthwhile on the track of the player.
 *
 * The order of work: find the track, collect the stations on it and the places where one could be,
 * find the way between them, choose the most promising routes, and try all engines on these.
 * Nothing here changes the game; commands are only tested.
 */

#include "stdafx.h"

#include <functional>
#include <queue>

#include "train_planner.h"
#include "articulated_vehicles.h"
#include "bridge.h"
#include "bridge_map.h"
#include "cargotype.h"
#include "command_func.h"
#include "company_base.h"
#include "company_func.h"
#include "core/backup_type.hpp"
#include "depot_map.h"
#include "economy_func.h"
#include "engine_base.h"
#include "engine_func.h"
#include "house.h"
#include "industry.h"
#include "landscape.h"
#include "linkgraph/linkgraph.h"
#include "misc/history_type.hpp"
#include "newgrf_engine.h"
#include "newgrf_industries.h"
#include "newgrf_station.h"
#include "order_base.h"
#include "pathfinder/follow_track.hpp"
#include "rail.h"
#include "rail_cmd.h"
#include "rail_design_build.h"
#include "rail_map.h"
#include "route_search.h"
#include "settings_type.h"
#include "station_base.h"
#include "station_cmd.h"
#include "station_func.h"
#include "station_map.h"
#include "subsidy_base.h"
#include "timer/timer_game_economy.h"
#include "timer/timer_game_tick.h"
#include "town.h"
#include "town_map.h"
#include "train.h"
#include "tunnelbridge.h"
#include "tunnelbridge_map.h"
#include "vehicle_cmd.h"

#include "table/strings.h"

#include "safeguards.h"

static constexpr uint32_t TICKS_PER_YEAR = Ticks::DAY_TICKS * EconomyTime::DAYS_IN_YEAR; ///< Length of a year.
static constexpr int YEARS_FOR_BUILDINGS = 20; ///< New stations have to earn their price within this time.
static constexpr int LINE_PROFIT_PERCENT = 75; ///< How much of the best profit the train for a new line has to make.
static constexpr uint32_t FULL_PERCENT = 80; ///< How much of the possible number of trains a line can take without waiting too much.
static constexpr uint MIN_FREE_CARGO = 8; ///< Less cargo per month is not worth a train.

/** Follow the track from one tile to the next, for trains of the local company. */
struct TrackStep {
	TileIndex tile; ///< The new tile.
	TrackdirBits trackdirs; ///< Where the train can go there.
	int skipped; ///< Number of tiles within a tunnel or on a bridge.
};

/** Get the next tile for a train, or \c std::nullopt. */
static std::optional<TrackStep> FollowTrack(TileIndex tile, Trackdir td, RailTypes railtypes)
{
	auto follow = [&](auto &&f) -> std::optional<TrackStep> {
		if (!f.Follow(tile, td)) return std::nullopt;
		return TrackStep{f.new_tile, f.new_td_bits, f.is_station ? 0 : f.tiles_skipped};
	};
	if (_settings_game.pf.forbid_90_deg) return follow(CFollowTrackRailNo90(_local_company, railtypes));
	return follow(CFollowTrackRail(_local_company, railtypes));
}

/** Whether a train may not go here because of a one-way signal. */
static bool IsAgainstSignal(TileIndex tile, Trackdir td)
{
	if (!IsPlainRailTile(tile)) return false;
	Track track = TrackdirToTrack(td);
	return HasSignalOnTrack(tile, track) && !HasSignalOnTrackdir(tile, td) && IsOnewaySignal(tile, track);
}

/** Get the directions on the tracks of a tile. */
static TrackdirBits GetRailTrackdirs(TileIndex tile)
{
	if (IsPlainRailTile(tile)) return TrackBitsToTrackdirBits(GetTrackBits(tile));
	return GetTileTrackStatus(tile, TransportType::Rail, RoadTramType::Invalid).trackdirs;
}

/** Whether there is track of the local company on a tile. */
static bool IsOwnTrack(TileIndex tile)
{
	switch (GetTileType(tile)) {
		case TileType::Railway: return IsTileOwner(tile, _local_company);
		case TileType::Station: return HasStationRail(tile) && IsTileOwner(tile, _local_company);
		case TileType::Road: return IsLevelCrossingTile(tile) && IsTileOwner(tile, _local_company);
		case TileType::TunnelBridge: return GetTunnelBridgeTransportType(tile) == TransportType::Rail && IsTileOwner(tile, _local_company);
		default: return false;
	}
}

/** The arguments of a platform for the command to build it. */
TileArea GetPlatformArea(const PlannedStop &stop)
{
	return stop.axis == Axis::X ? TileArea(stop.tile, stop.length, stop.tracks) : TileArea(stop.tile, stop.tracks, stop.length);
}

/**
 * Test whether a stop can be built, and what it costs.
 * @param stop The stop.
 * @param railtype The type of the track.
 * @return The cost or an error.
 */
CommandCost CheckPlannedStop(const PlannedStop &stop, RailType railtype)
{
	Backup<CompanyID> cur_company(_current_company, _local_company);
	CommandCost ret(ExpensesType::Construction);
	switch (stop.kind) {
		case PlannedStop::Kind::Existing: {
			const Station *st = Station::GetIfValid(stop.station);
			if (st == nullptr || st->owner != _local_company || !st->facilities.Test(StationFacility::Train)) ret = CMD_ERROR;
			break;
		}
		case PlannedStop::Kind::Siding: case PlannedStop::Kind::Head:
			ret = CheckRailDesign(stop.design_tile, railtype, stop.design, false);
			break;
		default:
			ret = Command<Commands::BuildRailStation>::Do({DoCommandFlag::Auto, DoCommandFlag::NoWater}, stop.tile, railtype, stop.axis, 1, stop.length, STAT_CLASS_DFLT, 0, stop.IsExtension() ? StationID::Invalid() : NEW_STATION, !stop.IsExtension());
			break;
	}
	cur_company.Restore();
	return ret;
}

/** Get the tracks that connect a depot to straight track. */
TrackBits GetDepotTracks(const PlannedDepot &depot)
{
	if (depot.straight) return DiagDirToDiagTrack(depot.dir);
	/* A depot with its exit to the south-east lies to the north-west of the track, and so on. */
	TrackBits tracks = DiagdirReachesTracks(depot.dir);
	tracks.Reset(DiagDirToDiagTrack(depot.dir));
	return tracks;
}

/**
 * Test whether a depot can be used or built, and what it costs.
 * @param depot The depot.
 * @param railtype The type of the track.
 * @return The cost or an error.
 */
CommandCost CheckPlannedDepot(const PlannedDepot &depot, RailType railtype)
{
	if (!depot.IsNew()) {
		if (!IsValidTile(depot.tile) || !IsRailDepotTile(depot.tile) || !IsTileOwner(depot.tile, _local_company)) return CMD_ERROR;
		return CommandCost();
	}

	Backup<CompanyID> cur_company(_current_company, _local_company);
	DoCommandFlags flags{DoCommandFlag::Auto, DoCommandFlag::NoWater};
	CommandCost total = Command<Commands::BuildRailDepot>::Do(flags, depot.tile, railtype, depot.dir);
	for (Track track : GetDepotTracks(depot)) {
		if (total.Failed()) break;
		CommandCost ret = Command<Commands::BuildRail>::Do(flags, depot.track, railtype, track, false);
		if (ret.Failed()) {
			total = ret;
		} else {
			total.AddCost(ret.GetCost());
		}
	}
	cur_company.Restore();
	return total;
}

/**
 * Whether the track only goes on straight at both sides of a tile. Otherwise a curve that is added to
 * the tile would meet the next one at 90 degrees, and trains cannot go there.
 * @param tile The tile with straight track.
 * @param axis Direction of the track.
 */
static bool IsStraightAround(TileIndex tile, Axis axis)
{
	DiagDirection side = AxisToDiagDir(axis);
	for (DiagDirection dir : {side, ReverseDiagDir(side)}) {
		TileIndex next = AddTileIndexDiffCWrap(tile, TileIndexDiffCByDiagDir(dir));
		if (next != INVALID_TILE && IsPlainRailTile(next)) {
			TrackBits reached = DiagdirReachesTracks(dir) & GetTrackBits(next);
			if (reached.Any() && reached != TrackBits{AxisToTrack(axis)}) return false;
		}
	}
	return true;
}

/** All that is found by the planner. */
struct TrainPlanner::Data {
	/** The parts of the work. */
	enum class Phase : uint8_t { Scan, Networks, Stops, Places, Ways, Choose, Examine, Done };

	/** A place to stop with all that is known about it. */
	struct Stop : PlannedStop {
		std::vector<TileIndex> anchors; ///< The existing track where trains arrive.
		uint network = 0; ///< The connected track it is part of.
		uint platforms = 1; ///< Number of platforms.
		uint waiting_trains = 0; ///< Number of trains that wait for a full load here.
		uint passing_trains = 0; ///< Number of trains that do not wait here, for a line that is not built yet.
		CargoTypes served{}; ///< Cargo that own trains collect already.
		bool may_wait = false; ///< Whether a waiting train leaves room for others.
		CargoTypes produces{}; ///< Cargo that comes from here.
		CargoTypes accepts{}; ///< Cargo that is wanted here.
		std::array<uint, NUM_CARGO> free{}; ///< Cargo per month for new trains.
		std::vector<IndustryID> industries; ///< The industries around.
		std::vector<TownID> towns; ///< The towns around.
	};

	/** A way between two stops. */
	struct Way {
		std::vector<RouteStep> steps; ///< For the travel time.
		std::vector<TileIndex> tiles; ///< To show it.
		RailTypes railtypes{}; ///< The types of track that are used.
		uint8_t length = 0; ///< Length of the platform at the end.
	};

	/** A combination of cargo and stops. */
	struct Route {
		size_t from, to; ///< The stops.
		CargoType cargo; ///< The cargo.
		bool both_ways; ///< Whether there is cargo for the way back.
		uint distance; ///< Distance in tiles.
		Money value; ///< To compare it with others.
		PlannedDepot depot; ///< Where to buy the train.
		uint need_percent = 0; ///< Bonus for how much the cargo is needed.
		bool subsidised = false; ///< Whether there is a subsidy for it.
	};

	/** A piece of track where a place for a new stop may be. */
	struct Place {
		TileIndex tile; ///< The track.
		uint distance; ///< Distance to what is to be served; low is good.
	};

	using NodeKey = uint32_t; ///< Tile and direction.
	static NodeKey MakeKey(TileIndex tile, Trackdir td) { return tile.base() << 4 | to_underlying(td); }
	static TileIndex KeyTile(NodeKey key) { return TileIndex{key >> 4}; }
	static Trackdir KeyTrackdir(NodeKey key) { return static_cast<Trackdir>(key & 0xF); }

	Phase phase = Phase::Done; ///< What is being done.
	static constexpr uint SINGLE_LINE_PERCENT = 70; ///< From how much shared track on it is a single line.

	size_t progress = 0; ///< How far it is.
	bool full = false; ///< Whether there was a route without room for another train.
	CompanyID company = CompanyID::Invalid(); ///< For whom this is.
	TileIndex wanted_track = INVALID_TILE; ///< Only look at the track that is connected to this.
	RailType line_railtype = INVALID_RAILTYPE; ///< Type of the track, when it is about a line that does not exist yet.
	Money line_cost = 0; ///< Price of that line.
	uint line_shared_percent = FULL_PERCENT; ///< The same as #FULL_PERCENT for track that is shared with #line_others.
	uint line_shared_gap = 0; ///< The same, but only where #line_others go as well.
	uint line_passing = 0; ///< Number of places where trains pass each other, if that line has only one track.
	uint line_section = 0; ///< Longest distance between these.
	uint line_end_section = 0; ///< The same next to the stations.
	uint line_gap = 0; ///< Longest distance between signals of that line, if it has a track for each direction.
	uint trains = 1; ///< Number of trains for each plan.
	std::vector<uint32_t> line_others; ///< How long other trains on that line need for their orders.
	uint line_free_places = UINT8_MAX; ///< How many trains can be added to those.
	uint32_t line_wait = 0; ///< How long trains wait for others on that line.
	bool line_single = false; ///< Whether that line only has room for one new train.

	std::vector<TileIndex> track; ///< All tiles with own track.
	std::unordered_map<uint32_t, uint> network; ///< Number of the connected track for each tile.
	std::vector<bool> network_used; ///< Whether there are trains on each network.
	std::vector<Stop> stops; ///< All stops.
	std::map<std::pair<StationID, CargoType>, uint> train_capacity; ///< Room per month on own trains, for each station.
	std::map<StationID, uint> waiting_trains; ///< Number of own trains that wait for a full load at each station.
	std::map<std::pair<uint, IndustryID>, std::vector<Place>> industry_places; ///< Where an industry can be reached.
	std::map<std::pair<uint, TownID>, std::vector<Place>> town_places; ///< Where a town can be reached.
	std::map<std::pair<size_t, size_t>, Way> ways; ///< The ways between stops.
	std::map<size_t, PlannedDepot> depots; ///< The best depot for each stop.
	std::vector<Route> routes; ///< The most promising routes.
	std::vector<std::vector<TrainPlan>> options; ///< For each route, the best number of wagons for each engine.
	std::map<std::pair<EngineID, CargoType>, std::pair<uint, Money>> capacities; ///< Room and price of wagons.

	void ScanRow(uint y);
	void FindNetworks(size_t index);
	void FindStops();
	void FindPlaces(size_t index);
	void ChoosePlaces();
	bool TryPlace(TileIndex tile);
	void FillStop(Stop &stop);
	void FindWays(size_t from);
	bool HasRoom(size_t from, size_t to) const;
	void ChooseRoutes();
	void Examine(size_t index);

	bool HasBlockSignals(TileIndex tile) const;
	void AddWay(size_t from, size_t to, const std::vector<NodeKey> &nodes);
	PlannedDepot FindDepot(size_t stop, size_t other);
	std::pair<uint, Money> GetCapacity(const Engine *e, CargoType cargo, TileIndex depot);
	std::optional<TrainPlan> Evaluate(size_t route, const Engine *engine, const Engine *wagon, uint wagons);
};

/** Collect the track in a row of the map. */
void TrainPlanner::Data::ScanRow(uint y)
{
	for (uint x = 0; x < Map::SizeX(); x++) {
		TileIndex tile = TileXY(x, y);
		if (IsOwnTrack(tile)) this->track.push_back(tile);
	}
}

/** Give all tiles that are connected to a tile the same number. */
void TrainPlanner::Data::FindNetworks(size_t index)
{
	TileIndex start = this->track[index];
	if (this->network.contains(start.base())) return;

	uint number = static_cast<uint>(this->network_used.size());
	this->network_used.push_back(false);
	std::vector<TileIndex> todo{start};
	this->network[start.base()] = number;
	while (!todo.empty()) {
		TileIndex tile = todo.back();
		todo.pop_back();
		RailTypes railtypes = GetAllCompatibleRailTypes(GetRailType(tile));
		for (Trackdir td : GetRailTrackdirs(tile)) {
			auto next = FollowTrack(tile, td, railtypes);
			if (next.has_value() && this->network.try_emplace(next->tile.base(), number).second) todo.push_back(next->tile);
		}
	}
}

/** Monthly amount of cargo a vehicle can move from a station, as a rough estimate. */
static uint EstimateMonthlyRoom(const Train *v, uint capacity)
{
	const Station *first = nullptr;
	uint distance = 0;
	for (const Order &order : v->Orders()) {
		if (!order.IsType(OT_GOTO_STATION)) continue;
		const Station *st = Station::GetIfValid(order.GetDestination().ToStationID());
		if (st == nullptr) continue;
		if (first == nullptr) first = st;
		distance = std::max(distance, DistanceManhattan(first->xy, st->xy));
	}
	/* Two calls per tick with 3/4 of the speed as progress. */
	uint ticks = 2 * distance * 16 * TILE_AXIAL_DISTANCE * 2 / 3 / std::max(1, v->GetDisplayMaxSpeed()) + 1000;
	return capacity * (TICKS_PER_YEAR / 12) / ticks;
}

/** Get how many trains of the player use a station, and how they load there. */
StationTrains CountStationTrains(StationID station)
{
	StationTrains result;
	for (const Train *v : Train::Iterate()) {
		if (!v->IsFrontEngine() || v->owner != _local_company) continue;
		bool stops = false, waits = false;
		for (const Order &order : v->Orders()) {
			if (!order.IsType(OT_GOTO_STATION) || order.GetDestination() != station) continue;
			stops = true;
			waits |= order.IsFullLoadOrder();
		}
		if (stops) (waits ? result.waiting : result.passing)++;
	}
	return result;
}

/** Collect the stations of the player, and what the trains there can carry. */
void TrainPlanner::Data::FindStops()
{
	for (const Train *v : Train::Iterate()) {
		if (v->owner != _local_company || !v->IsFrontEngine()) continue;
		if (auto it = this->network.find(v->tile.base()); it != this->network.end()) this->network_used[it->second] = true;

		CargoArray capacity{};
		for (const Train *u = v; u != nullptr; u = u->Next()) {
			if (u->cargo_cap > 0) capacity[u->cargo_type] += u->cargo_cap;
		}
		std::set<StationID> seen;
		for (const Order &order : v->Orders()) {
			if (!order.IsType(OT_GOTO_STATION) || order.GetLoadType() == OrderLoadType::NoLoad) continue;
			if (!seen.insert(order.GetDestination().ToStationID()).second) continue;
			if (order.IsFullLoadOrder()) this->waiting_trains[order.GetDestination().ToStationID()]++;
			for (const CargoSpec *cs : CargoSpec::Iterate()) {
				if (capacity[cs->Index()] == 0) continue;
				this->train_capacity[{order.GetDestination().ToStationID(), cs->Index()}] += EstimateMonthlyRoom(v, capacity[cs->Index()]);
			}
		}
	}

	for (const Station *st : Station::Iterate()) {
		if (st->owner != _local_company || !st->facilities.Test(StationFacility::Train)) continue;

		/* A station can have parts on tracks that are not connected. */
		std::map<uint, Stop> parts;
		std::map<uint, uint> platforms;
		std::map<uint, bool> ends;
		for (TileIndex tile : st->train_station) {
			if (!st->TileBelongsToRailStation(tile)) continue;
			auto it = this->network.find(tile.base());
			if (it == this->network.end()) continue;

			Stop &stop = parts[it->second];
			stop.kind = PlannedStop::Kind::Existing;
			stop.station = st->index;
			stop.tile = st->xy;
			stop.axis = GetRailStationAxis(tile);
			stop.network = it->second;
			stop.length = std::max<uint8_t>(stop.length, ClampTo<uint8_t>(st->GetPlatformLength(tile)));
			stop.anchors.push_back(tile);

			TileIndexDiff delta = TileOffsByAxis(stop.axis);
			if (!IsCompatibleTrainStationTile(tile - delta, tile)) platforms[it->second]++;
			for (Trackdir td : GetRailTrackdirs(tile)) {
				if (!FollowTrack(tile, td, GetAllCompatibleRailTypes(GetRailType(tile))).has_value()) ends[it->second] = true;
			}
		}
		for (auto &[number, stop] : parts) {
			stop.platforms = platforms[number];
			stop.waiting_trains = this->waiting_trains[st->index];
			stop.may_wait = platforms[number] > 1 || ends[number];
			this->FillStop(stop);
			this->stops.push_back(std::move(stop));
		}
	}
}

/** Get the amounts moved from a station per month. */
static uint GetMonthlyUsage(const GoodsEntry &ge)
{
	if (!LinkGraph::IsValidID(ge.link_graph)) return 0;
	const LinkGraph &lg = *LinkGraph::Get(ge.link_graph);
	if (ge.node >= lg.Size()) return 0;
	uint usage = 0;
	for (const auto &edge : lg[ge.node].edges) usage += lg.Monthly(edge.usage);
	return usage;
}

/** Get what a house produces per month on average, in 1/16; see TownGenerateCargoOriginal and TownGenerateCargoBinomial. */
static uint GetHouseProductionX16(uint rate)
{
	/* Each house gets a turn every 256 ticks. */
	uint turns_x16 = TICKS_PER_YEAR / 12 / 16;
	uint amount;
	if (_settings_game.economy.town_cargogen_mode == TownCargoGenMode::Original) {
		amount = (rate * rate / 16 + rate) * turns_x16 / 256;
	} else {
		amount = rate * turns_x16 / 16 / 4;
	}
	return amount * _settings_game.economy.town_cargo_scale / 100;
}

/** Find out what can be loaded and unloaded at a stop. */
void TrainPlanner::Data::FillStop(Stop &stop)
{
	const Station *st = stop.kind == PlannedStop::Kind::Existing ? Station::Get(stop.station) : nullptr;
	std::set<IndustryID> industries;
	std::set<TownID> towns;
	std::array<uint, NUM_CARGO> production{};
	std::array<uint64_t, NUM_CARGO> house_x16{};

	auto look = [&](TileIndex tile) {
		if (IsTileType(tile, TileType::Industry)) {
			const Industry *ind = Industry::GetByTile(tile);
			if (ind->neutral_station == nullptr || _settings_game.station.serve_neutral_industries) industries.insert(ind->index);
		} else if (IsTileType(tile, TileType::House) && IsHouseCompleted(tile)) {
			const HouseSpec *hs = HouseSpec::Get(GetHouseType(tile));
			towns.insert(GetTownIndex(tile));
			for (const CargoSpec *cs : CargoSpec::town_production_cargoes[TownProductionEffect::Passengers]) house_x16[cs->Index()] += GetHouseProductionX16(hs->population);
			for (const CargoSpec *cs : CargoSpec::town_production_cargoes[TownProductionEffect::Mail]) house_x16[cs->Index()] += GetHouseProductionX16(hs->mail_generation);
		}
	};
	if (st != nullptr) {
		for (TileIndex tile : st->catchment_tiles) look(tile);
		stop.accepts = GetAcceptanceMask(st);
	} else {
		TileArea area = GetPlatformArea(stop);
		uint radius = _settings_game.station.modified_catchment ? CA_TRAIN : CA_UNMODIFIED;
		for (TileIndex tile : TileArea(area).Expand(radius)) look(tile);
		CargoArray acceptance = GetAcceptanceAroundTiles(area.tile, area.w, area.h, radius).first;
		for (const CargoSpec *cs : CargoSpec::Iterate()) {
			if (acceptance[cs->Index()] >= 8) stop.accepts.Set(cs->Index());
		}
	}
	stop.industries.assign(industries.begin(), industries.end());
	stop.towns.assign(towns.begin(), towns.end());

	/* Own stations that already take some of it, with the cargo they take it from. */
	std::array<std::set<StationID>, NUM_CARGO> own;
	for (IndustryID id : industries) {
		Industry *ind = Industry::Get(id);
		for (const Industry::ProducedCargo &p : ind->produced) {
			if (!IsValidCargoType(p.cargo)) continue;
			std::set<Owner> rivals;
			for (const Station *near : ind->stations_near) {
				if (!near->goods[p.cargo].HasRating()) continue;
				if (near->owner == _local_company) {
					own[p.cargo].insert(near->index);
				} else {
					rivals.insert(near->owner);
				}
			}
			production[p.cargo] += p.history[LAST_MONTH].production / (1 + static_cast<uint>(rivals.size()));
		}
		for (const CargoSpec *cs : CargoSpec::Iterate()) {
			if (stop.accepts.Test(cs->Index()) && ind->IsCargoAccepted(cs->Index()) && IndustryTemporarilyRefusesCargo(ind, cs->Index())) stop.accepts.Reset(cs->Index());
		}
	}

	bool rival_in_town = false;
	if (!towns.empty()) {
		for (const Station *other : Station::Iterate()) {
			if (!other->TileIsInCatchment(stop.tile) && other != st) continue;
			for (const CargoSpec *cs : CargoSpec::Iterate()) {
				CargoType cargo = cs->Index();
				if (house_x16[cargo] == 0 || !other->goods[cargo].HasRating()) continue;
				if (other->owner == _local_company) {
					own[cargo].insert(other->index);
				} else {
					rival_in_town = true;
				}
			}
		}
	}

	for (const CargoSpec *cs : CargoSpec::Iterate()) {
		CargoType cargo = cs->Index();
		production[cargo] += static_cast<uint>(house_x16[cargo] / 16) / (rival_in_town ? 2 : 1);
		if (production[cargo] == 0) continue;

		uint usage = 0, room = 0;
		for (StationID id : own[cargo]) {
			uint used = GetMonthlyUsage(Station::Get(id)->goods[cargo]);
			auto it = this->train_capacity.find({id, cargo});
			usage += used;
			if (it != this->train_capacity.end() && it->second > used) room += it->second - used;
		}
		if (usage > 0 || room > 0) stop.served.Set(cargo);
		uint rating = GOOD_RATING;
		if (st != nullptr && st->goods[cargo].HasRating()) rating = std::max<uint>(rating, ToPercent8(st->goods[cargo].rating));
		uint free = GetFreeCargo(production[cargo], usage, rating, room);
		/* What waits already is spread over the first year. */
		if (st != nullptr && free > 0) free += st->goods[cargo].AvailableCount() / 12;
		stop.free[cargo] = free;
		if (free >= MIN_FREE_CARGO) stop.produces.Set(cargo);
	}
}

/** Look what a new stop at some track could reach. */
void TrainPlanner::Data::FindPlaces(size_t index)
{
	TileIndex tile = this->track[index];
	if (!IsPlainRailTile(tile) || HasSignals(tile) || !IsTileFlat(tile)) return;
	TrackBits bits = GetTrackBits(tile);
	if (bits != TrackBits{Track::X} && bits != TrackBits{Track::Y}) return;

	uint number = this->network[tile.base()];
	uint radius = _settings_game.station.modified_catchment ? CA_TRAIN : CA_UNMODIFIED;
	std::map<IndustryID, uint> industries;
	std::map<TownID, uint> people;
	for (TileIndex t : TileArea(tile, 1, 1).Expand(radius)) {
		if (IsTileType(t, TileType::Industry)) {
			auto [it, added] = industries.try_emplace(GetIndustryIndex(t), UINT_MAX);
			it->second = std::min(it->second, DistanceManhattan(t, tile));
		} else if (IsTileType(t, TileType::House)) {
			people[GetTownIndex(t)] += HouseSpec::Get(GetHouseType(t))->population;
		}
	}
	for (auto [id, distance] : industries) this->industry_places[{number, id}].push_back({tile, distance});
	for (auto [id, count] : people) {
		if (count >= 60) this->town_places[{number, id}].push_back({tile, UINT16_MAX - std::min<uint>(count, UINT16_MAX)});
	}
}

/** Whether trains here depend on signals that do not reserve a path; a platform could confuse them. */
bool TrainPlanner::Data::HasBlockSignals(TileIndex start) const
{
	RailTypes railtypes = GetAllCompatibleRailTypes(GetRailType(start));
	std::set<TileIndex> seen{start};
	std::vector<TileIndex> todo{start};
	while (!todo.empty()) {
		TileIndex tile = todo.back();
		todo.pop_back();
		if (IsPlainRailTile(tile) && HasSignals(tile) && tile != start) {
			for (Track track : GetTrackBits(tile)) {
				if (HasSignalOnTrack(tile, track) && !IsPbsSignal(GetSignalType(tile, track))) return true;
			}
			continue; // Another block begins.
		}
		for (Trackdir td : GetRailTrackdirs(tile)) {
			auto next = FollowTrack(tile, td, railtypes);
			if (next.has_value() && seen.insert(next->tile).second) todo.push_back(next->tile);
		}
	}
	return false;
}

/** Try to find room for a new stop at some track, and add it. */
bool TrainPlanner::Data::TryPlace(TileIndex tile)
{
	RailType railtype = GetRailType(tile);
	if (!HasRailTypeAvail(_local_company, railtype)) return false;
	Axis axis = GetTrackBits(tile) == TrackBits{Track::X} ? Axis::X : Axis::Y;
	TileIndexDiffC along = axis == Axis::X ? TileIndexDiffC{1, 0} : TileIndexDiffC{0, 1};

	Stop stop;
	stop.network = this->network[tile.base()];
	stop.axis = axis;
	stop.may_wait = true;

	auto accept = [&](TileIndex anchor) {
		stop.anchors = {anchor};
		this->FillStop(stop);
		if (stop.produces.None() && stop.accepts.None()) return false;
		this->stops.push_back(std::move(stop));
		return true;
	};
	/* Move by a number of tiles along the track. */
	auto shift = [&](TileIndex t, int n) { return TileAddWrap(t, along.x * n, along.y * n); };
	auto is_straight = [&](TileIndex t) {
		return t != INVALID_TILE && IsPlainRailTile(t) && IsTileOwner(t, _local_company) && !HasSignals(t) &&
			GetTrackBits(t) == TrackBits{AxisToTrack(axis)} && GetRailType(t) == railtype;
	};

	/* The end of a line, if there is one within a few tiles. */
	for (int direction : {-1, 1}) {
		TileIndex end = tile;
		int steps = 0;
		for (; steps < NEW_LENGTH && is_straight(shift(end, direction)); steps++) end = shift(end, direction);
		DiagDirection exit = AxisToDiagDir(axis);
		if (direction < 0) exit = ReverseDiagDir(exit);
		if (FollowTrack(end, DiagDirToDiagTrackdir(exit), GetAllCompatibleRailTypes(railtype)).has_value()) continue;

		for (uint8_t length = NEW_LENGTH; length >= MIN_NEW_LENGTH; length--) {
			for (int overlap = 0; overlap < length; overlap++) {
				/* The platform begins this many tiles before the end, or right behind it. */
				bool free = true;
				for (int i = 0; i < overlap; i++) free &= is_straight(shift(end, -direction * i));
				TileIndex near = shift(end, direction * (1 - overlap)), far = shift(end, direction * (length - overlap));
				if (!free || near == INVALID_TILE || far == INVALID_TILE) continue;
				/* There has to be some track left. */
				if (overlap > 0 && !IsOwnTrack(shift(end, -direction * overlap))) continue;

				stop.kind = PlannedStop::Kind::LineEnd;
				stop.tile = direction > 0 ? near : far;
				stop.length = length;
				CommandCost cost = CheckPlannedStop(stop, railtype);
				if (cost.Failed()) continue;
				stop.cost = cost.GetCost();
				return accept(overlap > 0 ? shift(end, -direction * overlap) : end);
			}
		}
	}

	if (!this->HasBlockSignals(tile)) {
		for (uint8_t length = NEW_LENGTH; length >= MIN_NEW_LENGTH; length--) {
			for (uint8_t rotation : {static_cast<uint8_t>(axis == Axis::X ? 0 : 1), static_cast<uint8_t>(axis == Axis::X ? 2 : 3)}) {
				RailDesignSpec spec{RailDesignType::SidePlatform, 1, length, rotation, false};
				const RailDesign design = GetRailDesign(spec);
				const RailDesignPort &port = design.ports.front();
				/* The row with the line is that of the connections. */
				int row = axis == Axis::X ? port.y : port.x;
				int middle = (axis == Axis::X ? design.width : design.height) / 2;
				TileIndex corner = axis == Axis::X ? TileAddWrap(tile, -middle, -row) : TileAddWrap(tile, -row, -middle);
				if (corner == INVALID_TILE) continue;

				bool fits = true;
				int size = axis == Axis::X ? design.width : design.height;
				for (int i = 0; i < size && fits; i++) {
					TileIndex t = axis == Axis::X ? TileAddWrap(corner, i, row) : TileAddWrap(corner, row, i);
					fits = is_straight(t) && IsStraightAround(t, axis);
				}
				if (!fits) continue;

				stop.kind = PlannedStop::Kind::Siding;
				stop.design = spec;
				stop.design_tile = corner;
				stop.length = length;
				CommandCost cost = CheckPlannedStop(stop, railtype);
				if (cost.Failed()) continue;
				stop.cost = cost.GetCost();
				for (const RailDesignTile &t : design.tiles) {
					if (!t.platform) continue;
					stop.tile = TileAddXY(corner, t.x, t.y);
					break;
				}
				return accept(tile);
			}
		}
	}

	/* Right on the line is only acceptable when nobody else needs it. */
	if (this->network_used[stop.network]) return false;
	for (uint8_t length = NEW_LENGTH; length >= MIN_NEW_LENGTH; length--) {
		TileIndex first = shift(tile, -length / 2);
		bool fits = first != INVALID_TILE;
		for (int i = 0; i < length && fits; i++) fits = is_straight(shift(first, i));
		if (!fits) continue;
		stop.kind = PlannedStop::Kind::OnLine;
		stop.tile = first;
		stop.length = length;
		stop.may_wait = false;
		CommandCost cost = CheckPlannedStop(stop, railtype);
		if (cost.Failed()) continue;
		stop.cost = cost.GetCost();
		return accept(tile);
	}
	return false;
}

/** Choose where to put new stops: at most one for each town or industry on each network. */
void TrainPlanner::Data::ChoosePlaces()
{
	static constexpr size_t MAX_TRIES = 24;

	auto served = [this](uint number, auto id, auto member) {
		return std::ranges::any_of(this->stops, [&](const Stop &stop) { return stop.network == number && std::ranges::find(stop.*member, id) != (stop.*member).end(); });
	};
	auto choose = [&](std::vector<Place> &places) {
		std::ranges::stable_sort(places, {}, &Place::distance);
		size_t step = std::max<size_t>(1, places.size() / MAX_TRIES);
		for (size_t i = 0; i < places.size(); i += step) {
			if (this->TryPlace(places[i].tile)) return;
		}
	};
	for (auto &[key, places] : this->industry_places) {
		if (!served(key.first, key.second, &Stop::industries)) choose(places);
	}
	for (auto &[key, places] : this->town_places) {
		if (!served(key.first, key.second, &Stop::towns)) choose(places);
	}
}

/**
 * Convert the pieces of a way to steps with speed limits, also for curves.
 * @param pieces Everything a train passes, in this order.
 * @return The steps for GetTravelTicks.
 */
std::vector<RouteStep> MakeRouteSteps(std::span<const WayPiece> pieces)
{
	std::vector<RouteStep> steps;
	Direction last_direction = Direction::Invalid;
	int last_turn = INT_MIN / 2;
	DirDiff last_side = DirDiff::Same;
	int position = 0; // In 1/16 of a tile.
	int slow_until = 0;
	uint16_t slow_speed = 0;

	for (const WayPiece &piece : pieces) {
		RouteStep step;
		step.length = IsDiagonalDirection(piece.direction) ? 16 : 11;
		step.climb = piece.climb;
		step.max_speed = piece.max_speed;

		/* Like Train::GetCurveSpeedLimit. */
		if (last_direction != Direction::Invalid && piece.direction != last_direction && _settings_game.vehicle.train_acceleration_model != AccelerationModel::Original) {
			DirDiff side = DirDifference(last_direction, piece.direction);
			int distance = position - last_turn;
			int limit = 0;
			if (side != DirDiff::Left45 && side != DirDiff::Right45) {
				limit = 61;
			} else if (distance < 16) {
				limit = 88;
			} else if (side == last_side && distance < 6 * 16) {
				int half_tiles = Clamp(distance / 8, 1, 12);
				limit = 232 - (13 - half_tiles) * (13 - half_tiles);
			}
			if (limit != 0) {
				limit += limit / 2 * piece.curve_speed;
				slow_speed = position < slow_until ? std::min<uint16_t>(slow_speed, limit) : limit;
				slow_until = position + 4 * 16;
			}
			last_turn = position;
			last_side = side;
		}
		last_direction = piece.direction;
		if (position < slow_until) step.max_speed = step.max_speed == 0 ? slow_speed : std::min(step.max_speed, slow_speed);

		steps.push_back(step);
		position += step.length;

		/* Within a tunnel or on a bridge. */
		step.climb = 0;
		step.length = 16;
		steps.insert(steps.end(), piece.inside, step);
		position += piece.inside * 16;
	}
	return steps;
}

/** Convert the nodes of a path to pieces with slopes and speed limits. */
void TrainPlanner::Data::AddWay(size_t from, size_t to, const std::vector<NodeKey> &nodes)
{
	/* Where the sides of a tile are. */
	auto height_at = [](TileIndex tile, DiagDirection side) {
		static constexpr std::pair<int, int> offset[] = {{0, 8}, {8, 15}, {15, 8}, {8, 0}};
		auto [x, y] = offset[to_underlying(side)];
		return GetSlopePixelZ(TileX(tile) * TILE_SIZE + x, TileY(tile) * TILE_SIZE + y, true);
	};

	Way way;
	std::vector<WayPiece> pieces;
	for (size_t i = 0; i < nodes.size(); i++) {
		TileIndex tile = KeyTile(nodes[i]);
		Trackdir td = KeyTrackdir(nodes[i]);
		const RailTypeInfo *rti = GetRailTypeInfo(GetRailType(tile));
		way.tiles.push_back(tile);
		way.railtypes.Set(GetRailType(tile));

		WayPiece piece{TrackdirToDirection(td), 0, rti->max_speed, rti->curve_speed, 0};
		if (!IsTileType(tile, TileType::TunnelBridge)) {
			int rise = height_at(tile, TrackdirToExitdir(td)) - height_at(tile, TrackdirToExitdir(ReverseTrackdir(td)));
			if (abs(rise) > 2) piece.climb = rise > 0 ? 1 : -1;
		} else if (IsBridge(tile)) {
			uint16_t bridge = GetBridgeSpec(GetBridgeType(tile))->speed;
			piece.max_speed = piece.max_speed == 0 ? bridge : std::min(piece.max_speed, bridge);
		}
		if (i + 1 < nodes.size() && IsTileType(tile, TileType::TunnelBridge) && IsTileType(KeyTile(nodes[i + 1]), TileType::TunnelBridge)) {
			piece.inside = GetTunnelBridgeLength(tile, KeyTile(nodes[i + 1]));
		}
		pieces.push_back(piece);
	}
	way.steps = MakeRouteSteps(pieces);

	const Stop &stop = this->stops[to];
	way.length = stop.length;
	if (stop.kind == PlannedStop::Kind::Existing) way.length = ClampTo<uint8_t>(Station::Get(stop.station)->GetPlatformLength(KeyTile(nodes.back())));
	this->ways[{from, to}] = std::move(way);
}

/** Find the ways from a stop to all others. */
void TrainPlanner::Data::FindWays(size_t from)
{
	const Stop &start = this->stops[from];
	std::unordered_map<uint32_t, size_t> targets;
	for (size_t i = 0; i < this->stops.size(); i++) {
		const Stop &other = this->stops[i];
		if (i == from || other.network != start.network || DistanceManhattan(start.tile, other.tile) < MIN_DISTANCE) continue;
		if (!start.produces.Any(other.accepts) && !other.produces.Any(start.accepts)) continue;
		for (TileIndex tile : other.anchors) targets[tile.base()] = i;
	}
	if (targets.empty()) return;

	struct Node {
		uint cost;
		NodeKey previous;
	};
	std::unordered_map<NodeKey, Node> nodes;
	using Item = std::pair<uint, NodeKey>;
	std::priority_queue<Item, std::vector<Item>, std::greater<>> queue;
	for (TileIndex tile : start.anchors) {
		for (Trackdir td : GetRailTrackdirs(tile)) {
			if (IsAgainstSignal(tile, td)) continue;
			nodes[MakeKey(tile, td)] = {0, UINT32_MAX};
			queue.emplace(0, MakeKey(tile, td));
		}
	}
	std::set<size_t> wanted, found;
	for (auto [tile, index] : targets) wanted.insert(index);

	RailTypes railtypes = GetAllCompatibleRailTypes(GetRailType(start.anchors.front()));
	while (!queue.empty() && found.size() < wanted.size()) {
		auto [cost, key] = queue.top();
		queue.pop();
		if (nodes[key].cost < cost) continue;
		TileIndex tile = KeyTile(key);
		Trackdir td = KeyTrackdir(key);

		auto it = targets.find(tile.base());
		if (it != targets.end() && !found.contains(it->second)) {
			/* Go on to the end of the platform. */
			auto next = FollowTrack(tile, td, railtypes);
			auto after = next.has_value() ? targets.find(next->tile.base()) : targets.end();
			if (this->stops[it->second].kind != PlannedStop::Kind::Existing || after == targets.end() || after->second != it->second) {
				found.insert(it->second);
				std::vector<NodeKey> path;
				for (NodeKey k = key; k != UINT32_MAX; k = nodes[k].previous) path.push_back(k);
				std::ranges::reverse(path);
				this->AddWay(from, it->second, path);
			}
		}

		auto next = FollowTrack(tile, td, railtypes);
		if (!next.has_value()) continue;
		for (Trackdir next_td : next->trackdirs) {
			if (IsAgainstSignal(next->tile, next_td)) continue;
			uint next_cost = cost + (IsDiagonalTrackdir(next_td) ? 16 : 11) + 16 * next->skipped;
			NodeKey next_key = MakeKey(next->tile, next_td);
			auto [entry, added] = nodes.try_emplace(next_key, Node{next_cost, key});
			if (!added) {
				if (entry->second.cost <= next_cost) continue;
				entry->second = {next_cost, key};
			}
			queue.emplace(next_cost, next_key);
		}
	}
}

/**
 * Find the nearest depot from which a train can go to a stop, or a place for a new one.
 * @param index The stop.
 * @param other The other stop of the route; nothing may be built there.
 */
PlannedDepot TrainPlanner::Data::FindDepot(size_t index, size_t other)
{
	const Stop &stop = this->stops[index];
	RailTypes railtypes = GetAllCompatibleRailTypes(GetRailType(stop.anchors.front()));

	/* The land that will be used by new stops. */
	auto is_reserved = [this, index, other](TileIndex tile) {
		for (size_t i : {index, other}) {
			const Stop &s = this->stops[i];
			if (s.kind == PlannedStop::Kind::Existing) continue;
			TileArea area = GetPlatformArea(s);
			if (s.kind == PlannedStop::Kind::Siding) {
				const RailDesign design = GetRailDesign(s.design);
				area = TileArea(s.design_tile, design.width, design.height);
			}
			if (area.Expand(1).Contains(tile)) return true;
		}
		return false;
	};

	PlannedDepot place;
	std::set<NodeKey> seen;
	std::deque<NodeKey> todo;
	/* Go backwards: everything is mirrored. */
	for (TileIndex tile : stop.anchors) {
		for (Trackdir td : GetRailTrackdirs(tile)) {
			if (seen.insert(MakeKey(tile, td)).second) todo.push_back(MakeKey(tile, td));
		}
	}
	while (!todo.empty()) {
		NodeKey key = todo.front();
		todo.pop_front();
		auto next = FollowTrack(KeyTile(key), KeyTrackdir(key), railtypes);
		if (!next.has_value()) continue;
		TileIndex tile = next->tile;
		if (IsRailDepotTile(tile)) return {tile, INVALID_TILE, GetRailDepotDirection(tile), 0};

		for (Trackdir td : next->trackdirs) {
			if (IsAgainstSignal(tile, ReverseTrackdir(td))) continue;
			if (seen.insert(MakeKey(tile, td)).second) todo.push_back(MakeKey(tile, td));
		}

		if (place.tile != INVALID_TILE || !IsPlainRailTile(tile) || HasSignals(tile) || !IsTileFlat(tile) || is_reserved(tile)) continue;
		TrackBits bits = GetTrackBits(tile);
		if (bits != TrackBits{Track::X} && bits != TrackBits{Track::Y}) continue;
		if (!IsStraightAround(tile, bits == TrackBits{Track::X} ? Axis::X : Axis::Y)) continue;
		RailType railtype = GetRailType(tile);
		if (!HasRailTypeAvail(_local_company, railtype)) continue;
		DiagDirection side = AxisToDiagDir(bits == TrackBits{Track::X} ? Axis::Y : Axis::X);
		for (DiagDirection exit : {side, ReverseDiagDir(side)}) {
			TileIndex depot = AddTileIndexDiffCWrap(tile, TileIndexDiffCByDiagDir(ReverseDiagDir(exit)));
			if (depot == INVALID_TILE || IsOwnTrack(depot) || is_reserved(depot)) continue;
			PlannedDepot candidate{depot, tile, exit, 0};
			CommandCost cost = CheckPlannedDepot(candidate, railtype);
			if (cost.Failed()) continue;
			candidate.cost = cost.GetCost();
			place = candidate;
			break;
		}
	}
	return place;
}

/**
 * Whether another train fits between two stops without blocking those that are there.
 * On a single line a train can only leave when the one coming towards it has a platform to go to. When there
 * are as many platforms as trains at both ends that always works, otherwise all may end up waiting for each other.
 */
bool TrainPlanner::Data::HasRoom(size_t from, size_t to) const
{
	const Way &there = this->ways.at({from, to}), &back = this->ways.at({to, from});
	const Stop &a = this->stops[from], &b = this->stops[to];
	std::set<TileIndex> tiles(there.tiles.begin(), there.tiles.end());
	size_t shared = std::ranges::count_if(back.tiles, [&tiles](TileIndex tile) { return tiles.contains(tile); });
	auto has_signals = [](TileIndex tile) { return IsPlainRailTile(tile) && HasSignals(tile); };
	bool signals = std::ranges::any_of(there.tiles, has_signals) || std::ranges::any_of(back.tiles, has_signals);
	/* With two tracks they only share what is in front of the stations. */
	bool single = shared * 100 > std::min(there.tiles.size(), back.tiles.size()) * SINGLE_LINE_PERCENT;
	if (signals && !single) return true;

	tiles.insert(back.tiles.begin(), back.tiles.end());
	uint at_a = 0, at_b = 0, any = 0;
	for (const Train *v : Train::Iterate()) {
		if (v->owner != this->company || !v->IsFrontEngine()) continue;
		auto calls_at = [v](const Stop &stop) {
			return stop.kind == PlannedStop::Kind::Existing && std::ranges::any_of(v->Orders(), [&stop](const Order &o) { return o.IsType(OT_GOTO_STATION) && o.GetDestination() == stop.station; });
		};
		bool uses_a = calls_at(a), uses_b = calls_at(b);
		if (!uses_a && !uses_b) {
			if (!tiles.contains(v->tile)) continue;
			/* It passes through. */
			uses_a = uses_b = true;
		}
		any++;
		at_a += uses_a;
		at_b += uses_b;
	}
	/* Block signals let trains drive towards each other on a single line. */
	auto has_block_signals = [](TileIndex tile) {
		if (!IsPlainRailTile(tile) || !HasSignals(tile)) return false;
		return std::ranges::any_of(std::initializer_list<Track>{Track::X, Track::Y, Track::Upper, Track::Lower, Track::Left, Track::Right}, [tile](Track track) {
			return GetTrackBits(tile).Test(track) && HasSignalOnTrack(tile, track) && !IsPbsSignal(GetSignalType(tile, track));
		});
	};
	if (!signals || std::ranges::any_of(tiles, has_block_signals)) return any == 0;
	return at_a < a.platforms && at_b < b.platforms;
}

/** Compare all combinations roughly, and keep the best. */
void TrainPlanner::Data::ChooseRoutes()
{
	for (const auto &[key, way] : this->ways) {
		auto [from, to] = key;
		auto back = this->ways.find({to, from});
		if (back == this->ways.end()) continue; // There is no way back.
		if (this->line_railtype == INVALID_RAILTYPE && !this->HasRoom(from, to)) {
			this->full = true;
			continue;
		}
		const Stop &a = this->stops[from], &b = this->stops[to];
		uint distance = DistanceManhattan(a.tile, b.tile);
		/* About the time at 100 km/h. */
		uint16_t periods = ClampTo<uint16_t>(distance * 20 / Ticks::CARGO_AGING_TICKS + 1);

		for (CargoType cargo : a.produces & b.accepts) {
			bool both_ways = b.produces.Test(cargo) && a.accepts.Test(cargo);
			if (both_ways && from > to) continue; // The same again.
			uint amount = std::min<uint>(a.free[cargo] + (both_ways ? b.free[cargo] : 0), 1000);

			Route route{from, to, cargo, both_ways, distance, GetTransportedGoodsIncome(amount, distance, periods, cargo), {}};
			/* An industry that gets little needs it most. */
			for (IndustryID id : b.industries) {
				const Industry *ind = Industry::Get(id);
				if (!ind->IsCargoAccepted(cargo) || !ind->IsCargoProduced()) continue;
				auto it = std::ranges::find(ind->accepted, cargo, &Industry::AcceptedCargo::cargo);
				uint gets = it != ind->accepted.end() && it->history != nullptr ? (*it->history)[LAST_MONTH].accepted : 0;
				route.need_percent = std::max(route.need_percent, gets >= 200 ? 0 : (200 - gets) / 8);
			}
			for (const Subsidy *s : Subsidy::Iterate()) {
				if (s->cargo_type != cargo || (s->IsAwarded() && s->awarded != _local_company)) continue;
				auto matches = [](const Source &source, const Stop &stop) {
					if (source.type == SourceType::Industry) return std::ranges::find(stop.industries, source.ToIndustryID()) != stop.industries.end();
					if (source.type == SourceType::Town) return std::ranges::find(stop.towns, source.ToTownID()) != stop.towns.end();
					return false;
				};
				if (matches(s->src, a) && matches(s->dst, b)) route.subsidised = true;
			}
			this->routes.push_back(route);
		}
	}
	std::ranges::stable_sort(this->routes, std::greater{}, &Route::value);

	/* Keep some variety. */
	std::map<std::pair<size_t, CargoType>, uint> count;
	std::erase_if(this->routes, [&count](const Route &r) { return ++count[{r.from, r.cargo}] > 4; });
	if (this->routes.size() > MAX_ROUTES) this->routes.resize(MAX_ROUTES);
	this->options.resize(this->routes.size());
}

/** Whether something is true for all types of track. */
template <typename F>
static bool AreAll(RailTypes railtypes, F &&f)
{
	for (RailType rt : railtypes) {
		if (!f(rt)) return false;
	}
	return true;
}

/** Get the length of an engine or wagon in 1/16 of a tile. */
static uint GetPartLength(const Engine *e)
{
	const RailVehicleInfo &rvi = e->VehInfo<RailVehicleInfo>();
	uint shorten = GetEngineProperty(e->index, PROP_TRAIN_SHORTEN_FACTOR, rvi.shorten_factor);
	uint length = VEHICLE_LENGTH - Clamp(shorten, 0U, VEHICLE_LENGTH - 1);
	return length * ((rvi.railveh_type == RailVehicleType::Multihead ? 2 : 1) + CountArticulatedParts(e->index));
}

/** Get the room for a cargo in a wagon, and the price including the conversion. */
std::pair<uint, Money> TrainPlanner::Data::GetCapacity(const Engine *e, CargoType cargo, TileIndex depot)
{
	if (auto it = this->capacities.find({e->index, cargo}); it != this->capacities.end()) return it->second;

	std::pair<uint, Money> result{0, 0};
	if (e->GetDefaultCargoType() == cargo || e->info.refit_mask.Test(cargo)) {
		result = {e->GetDisplayDefaultCapacity(), e->GetCost()};
		if (depot != INVALID_TILE && IsRailDepotTile(depot)) {
			Backup<CompanyID> cur_company(_current_company, _local_company);
			auto [cost, veh, capacity, mail, all] = Command<Commands::BuildVehicle>::Do(DoCommandFlag::QueryCost, depot, e->index, false, cargo, ClientID::Invalid);
			cur_company.Restore();
			if (cost.Succeeded()) result = {all[cargo], cost.GetCost()};
		}
	}
	this->capacities[{e->index, cargo}] = result;
	return result;
}

/** Calculate what a train would earn. */
std::optional<TrainPlan> TrainPlanner::Data::Evaluate(size_t index, const Engine *engine, const Engine *wagon, uint wagons)
{
	const Route &route = this->routes[index];
	const Stop &from = this->stops[route.from], &to = this->stops[route.to];
	const Way &there = this->ways.at({route.from, route.to}), &back = this->ways.at({route.to, route.from});
	const CargoSpec *cs = CargoSpec::Get(route.cargo);

	auto [capacity, wagon_price] = this->GetCapacity(wagon, route.cargo, route.depot.IsNew() ? INVALID_TILE : route.depot.tile);
	if (capacity == 0) return std::nullopt;

	const RailVehicleInfo &wagon_info = wagon->VehInfo<RailVehicleInfo>();
	TrainFigures figures;
	figures.length = GetPartLength(engine) + wagons * GetPartLength(wagon);
	figures.weight_empty = engine->GetDisplayWeight() + wagons * wagon->GetDisplayWeight();
	figures.weight_cargo = static_cast<uint32_t>(cs->WeightOfNUnitsInTrain(capacity * wagons));
	figures.power = engine->GetPower();
	figures.max_te = engine->GetDisplayMaxTractiveEffort();
	figures.max_speed = engine->GetDisplayMaxSpeed();
	if (_settings_game.vehicle.wagon_speed_limits) {
		uint limit = GetEngineProperty(wagon->index, PROP_TRAIN_SPEED, wagon_info.max_speed);
		if (limit != 0 && limit != UINT16_MAX) figures.max_speed = std::min<uint16_t>(figures.max_speed, limit);
	}
	uint8_t drag = engine->VehInfo<RailVehicleInfo>().air_drag;
	if (drag == 0) {
		drag = figures.max_speed <= 10 ? 192 : std::max(2048 / figures.max_speed, 1);
	} else if (drag == 1) {
		drag = 0;
	}
	uint parts = wagons * (1 + CountArticulatedParts(wagon->index)) + 1;
	figures.air_drag = drag + 3 * drag * parts / 20;
	figures.maglev = AreAll(there.railtypes, [](RailType rt) { return GetRailTypeInfo(rt)->acceleration_type == VehicleAccelerationModel::Maglev; });

	uint8_t steepness = _settings_game.vehicle.train_slope_steepness;
	auto ticks_there = GetTravelTicks(figures, there.steps, true, steepness);
	auto ticks_back = GetTravelTicks(figures, back.steps, route.both_ways, steepness);
	if (!ticks_there.has_value() || !ticks_back.has_value()) return std::nullopt;
	/* Trains break down, and wait for each other now and then. */
	uint slower = _settings_game.difficulty.vehicle_breakdowns == VehicleBreakdowns::None ? 103 : _settings_game.difficulty.vehicle_breakdowns == VehicleBreakdowns::Reduced ? 108 : 115;
	*ticks_there = *ticks_there * slower / 100;
	*ticks_back = *ticks_back * slower / 100;

	/* Loading: a small amount every 40 ticks. */
	uint load_amount = std::max<uint>(1, wagon->info.load_amount);
	uint once = _settings_game.order.gradual_loading ? CeilDiv(capacity, load_amount) * 40 : 100;
	TripFigures trip;
	trip.ticks_travel = *ticks_there + *ticks_back + this->line_wait;
	trip.ticks_station = (route.both_ways ? 4 : 2) * once + 200;
	trip.ticks_year = TICKS_PER_YEAR;
	trip.capacity = capacity * wagons;
	trip.cargo_there = from.free[route.cargo] * 12 / this->trains;
	trip.cargo_back = route.both_ways ? to.free[route.cargo] * 12 / this->trains : 0;
	trip.full_load = !route.both_ways && from.may_wait;
	TripResult trips = GetTrips(trip);
	/* Nobody else comes for the cargo: then the rating depends on this train alone. The less it gets, the longer it waits. */
	bool alone_there = !from.served.Test(route.cargo), alone_back = route.both_ways && !to.served.Test(route.cargo);
	if (alone_there || alone_back) {
		const uint there = trip.cargo_there, back = trip.cargo_back;
		for (int i = 0; i < 4 && trips.trips_x16 != 0; i++) {
			uint32_t cycle = static_cast<uint32_t>(static_cast<uint64_t>(TICKS_PER_YEAR) * 16 / trips.trips_x16) / this->trains;
			uint rating = GetServiceRating(std::min(trip.ticks_travel, cycle), cycle, figures.max_speed);
			if (alone_there) trip.cargo_there = there * std::min(rating, GOOD_RATING) / GOOD_RATING;
			if (alone_back) trip.cargo_back = back * std::min(rating, GOOD_RATING) / GOOD_RATING;
			trips = GetTrips(trip);
		}
	}
	/* When trains that wait for a full load occupy all platforms, the others have to take turns. With the same cargo that is
	 * part of the amount already, unless there is only one platform. */
	if (from.waiting_trains >= from.platforms && (from.platforms == 1 || !from.served.Test(route.cargo))) trips.trips_x16 = trips.trips_x16 * from.platforms / (from.waiting_trains + 1);
	if (trips.trips_x16 == 0) return std::nullopt;

	auto income = [&](uint load, uint32_t ticks) -> Money {
		if (load == 0) return 0;
		return GetTransportedGoodsIncome(load, route.distance, ClampTo<uint16_t>((ticks + once / 2) / Ticks::CARGO_AGING_TICKS), route.cargo);
	};
	Money yearly = (income(trips.load_there, *ticks_there) + income(trips.load_back, *ticks_back)) * static_cast<int64_t>(trips.trips_x16) / 16;
	if (route.subsidised) {
		static constexpr int factor_x2[] = {3, 4, 6, 8};
		yearly = yearly * factor_x2[std::min<uint>(_settings_game.difficulty.subsidy_multiplier, 3)] / 2;
	}

	TrainPlan plan;
	plan.cargo = route.cargo;
	plan.both_ways = route.both_ways;
	plan.full_load = trip.full_load;
	plan.from = from;
	plan.to = to;
	for (IndustryID id : from.industries) {
		if (Industry::Get(id)->IsCargoProduced(route.cargo)) plan.from.industry = id;
	}
	for (IndustryID id : to.industries) {
		if (Industry::Get(id)->IsCargoAccepted(route.cargo)) plan.to.industry = id;
	}
	if (!from.towns.empty()) plan.from.town = from.towns.front();
	if (!to.towns.empty()) plan.to.town = to.towns.front();
	plan.depot = route.depot;
	plan.railtype = this->line_railtype != INVALID_RAILTYPE ? this->line_railtype : GetRailType(from.anchors.front());
	plan.engine = engine->index;
	plan.wagon = wagon->index;
	plan.wagons = static_cast<uint8_t>(wagons);
	plan.trains = static_cast<uint8_t>(this->trains);
	plan.train_price = (engine->GetCost() + wagon_price * static_cast<int64_t>(wagons)) * static_cast<int64_t>(this->trains);
	Money building = from.cost + to.cost + route.depot.cost + this->line_cost;
	plan.price = plan.train_price + building;
	int life = std::max(1, engine->info.lifelength.base() + _settings_game.vehicle.extend_vehicle_life);
	plan.yearly = (yearly - engine->GetRunningCost() - wagon->GetRunningCost() * static_cast<int64_t>(wagons)) * static_cast<int64_t>(this->trains);
	plan.profit = plan.yearly - plan.train_price / life - building / YEARS_FOR_BUILDINGS;
	plan.amount = from.free[route.cargo] + (route.both_ways ? to.free[route.cargo] : 0);
	plan.distance = route.distance;
	plan.ticks = *ticks_there;
	plan.route = index;
	if (this->line_passing > 0) {
		/* On each part of the track there is only one train at a time, and all of them go through it twice. */
		uint train = CeilDiv(figures.length, TILE_SIZE);
		uint32_t tile = *ticks_there / std::max(1U, route.distance) + 1;
		uint32_t enter = (from.length + 6) * 2 * tile;
		uint32_t cycle = trip.ticks_travel + trip.ticks_station;
		uint32_t turn = 2 * (this->line_section + 2 * train + 4) * tile;
		/* The next train can come to a platform only when the one before has left it, and the track to the first passing place. */
		uint32_t stay = (route.both_ways ? 2 : 1) * once + 100 + enter;
		turn = std::max(turn, stay + 2 * (this->line_end_section + train) * tile);
		uint32_t room = static_cast<uint32_t>(static_cast<uint64_t>(cycle) * FULL_PERCENT / 100 / turn);
		/* One place where a train can wait always has to be free, or else nothing moves anymore. */
		plan.max_trains = static_cast<uint8_t>(Clamp<uint32_t>(room, 1, 2 * this->line_passing + 1));
	}
	if (this->line_gap > 0) {
		/* Trains follow each other at the distance of the signals, and take turns at the platforms and in front of them. */
		uint train = CeilDiv(figures.length, TILE_SIZE);
		uint32_t tile = *ticks_there / std::max(1U, route.distance) + 1;
		uint32_t follow = (this->line_gap + 2 * train + 2) * tile;
		uint32_t shared_follow = (this->line_shared_gap + 2 * train + 2) * tile;
		uint32_t enter = (from.length + 6) * 2 * tile; // Slowly.
		uint32_t stay = (route.both_ways ? 2 : 1) * once + 100 + 2 * enter;
		uint32_t cycle = trip.ticks_travel + trip.ticks_station;
		/* Trains of other lines are only in the way on the shared track and at the stations that were there before. */
		auto get_free = [](const Stop &stop) { return stop.platforms - std::min(stop.platforms, stop.waiting_trains); };
		uint32_t turn = std::max(follow, enter), shared_turn = std::max(shared_follow, enter);
		for (const auto *stop : {&from, &to}) {
			/* Other trains that wait for a full load keep their platforms. */
			uint32_t stop_turn = stay / std::max(1U, get_free(*stop));
			turn = std::max(turn, stop_turn);
			if (stop->kind == PlannedStop::Kind::Existing) shared_turn = std::max(shared_turn, stop_turn);
		}
		int64_t room = static_cast<int64_t>(cycle) * FULL_PERCENT / turn;
		int64_t shared_room = static_cast<int64_t>(cycle) * this->line_shared_percent / shared_turn;
		for (uint32_t other : this->line_others) shared_room -= static_cast<int64_t>(cycle) * 100 / other;
		if (!this->line_others.empty()) room = std::min(std::max<int64_t>(room, 100), shared_room);
		plan.max_trains = static_cast<uint8_t>(Clamp<int64_t>(room / 100, this->line_others.empty() ? 1 : 0, this->line_single ? 1 : 99));
		if (!this->line_others.empty()) plan.max_trains = static_cast<uint8_t>(std::min<uint>(plan.max_trains, this->line_free_places));
		/* When there is not enough cargo, trains stand at the platforms. If that takes all of them, others can't pass. */
		if (plan.full_load && from.kind == PlannedStop::Kind::Existing && this->trains > 1) {
			uint64_t real_cycle = static_cast<uint64_t>(TICKS_PER_YEAR) * 16 / trips.trips_x16;
			uint64_t standing = real_cycle > cycle ? this->trains * (real_cycle - cycle) * 100 / real_cycle : 0;
			if (standing > get_free(from) * 100) plan.max_trains = std::min<uint8_t>(plan.max_trains, static_cast<uint8_t>(this->trains - 1));
			/* The trains that are there already get the cargo first, so the new ones wait longer. */
			if (from.waiting_trains > 0) plan.max_trains = static_cast<uint8_t>(std::min<uint>(plan.max_trains, get_free(from) + 1));
			/* And trains that do not wait need a platform as well. Maybe they bring what this cargo is made of. */
			if (from.passing_trains > 0) plan.max_trains = static_cast<uint8_t>(std::min<uint>(plan.max_trains, std::max(1U, get_free(from) - 1)));
		}
	}
	return plan;
}

/** Try all engines on a route. */
void TrainPlanner::Data::Examine(size_t index)
{
	Route &route = this->routes[index];
	if (this->line_railtype == INVALID_RAILTYPE) route.depot = this->FindDepot(route.from, route.to);
	if (route.depot.tile == INVALID_TILE) return;

	const Way &there = this->ways.at({route.from, route.to}), &back = this->ways.at({route.to, route.from});
	RailTypes railtypes = there.railtypes | back.railtypes;
	if (this->line_railtype == INVALID_RAILTYPE) railtypes.Set(GetRailType(route.depot.IsNew() ? route.depot.track : route.depot.tile));
	uint max_length = std::min<uint>({there.length, back.length, _settings_game.vehicle.max_train_length}) * TILE_SIZE;

	std::vector<const Engine *> engines, wagons;
	for (const Engine *e : Engine::IterateType(VehicleType::Train)) {
		if (!IsEngineBuildable(e->index, VehicleType::Train, _local_company) || e->IsVariantHidden(_local_company)) continue;
		const RailVehicleInfo &rvi = e->VehInfo<RailVehicleInfo>();
		if (rvi.railveh_type == RailVehicleType::Wagon) {
			if (!AreAll(railtypes, [&rvi](RailType rt) { return IsCompatibleRail(rvi.railtypes, rt); })) continue;
			if (this->GetCapacity(e, route.cargo, route.depot.IsNew() ? INVALID_TILE : route.depot.tile).first > 0) wagons.push_back(e);
		} else if (e->GetPower() > 0 && AreAll(railtypes, [&rvi](RailType rt) { return HasPowerOnRail(rvi.railtypes, rt); })) {
			engines.push_back(e);
		}
	}
	if (wagons.empty() || engines.empty()) return;

	/* Of the wagons only those with the most room for their length, and the fastest of these. */
	auto density = [&](const Engine *e) { return this->capacities[{e->index, route.cargo}].first * 100 / GetPartLength(e); };
	auto speed = [](const Engine *e) { uint s = e->VehInfo<RailVehicleInfo>().max_speed; return s == 0 ? UINT16_MAX : s; };
	const Engine *roomy = *std::ranges::max_element(wagons, {}, [&](const Engine *e) { return std::pair(density(e), speed(e)); });
	const Engine *fast = *std::ranges::max_element(wagons, {}, [&](const Engine *e) { return std::pair(speed(e), density(e)); });
	std::vector<const Engine *> best_wagons{roomy};
	if (fast != roomy && _settings_game.vehicle.wagon_speed_limits) best_wagons.push_back(fast);

	/* Leave out engines when another one is better in every way. */
	std::vector<const Engine *> all = engines;
	std::erase_if(engines, [&all](const Engine *e) {
		return std::ranges::any_of(all, [e](const Engine *o) {
			if (o == e || o->GetPower() < e->GetPower() || o->GetDisplayMaxSpeed() < e->GetDisplayMaxSpeed() || o->GetDisplayMaxTractiveEffort() < e->GetDisplayMaxTractiveEffort()) return false;
			if (o->GetCost() > e->GetCost() || o->GetRunningCost() > e->GetRunningCost()) return false;
			return o->index < e->index || o->GetPower() > e->GetPower() || o->GetDisplayMaxSpeed() > e->GetDisplayMaxSpeed() || o->GetCost() < e->GetCost() || o->GetRunningCost() < e->GetRunningCost();
		});
	});

	std::vector<TrainPlan> &result = this->options[index];
	for (const Engine *engine : engines) {
		for (const Engine *wagon : best_wagons) {
			uint engine_length = GetPartLength(engine), wagon_length = GetPartLength(wagon);
			if (engine_length + wagon_length > max_length) continue;
			uint most = std::min<uint>((max_length - engine_length) / wagon_length, 99);
			uint worse = 0;
			Money best = INT64_MIN;
			for (uint n = 1; n <= most && worse < 3; n++) {
				auto plan = this->Evaluate(index, engine, wagon, n);
				if (!plan.has_value()) {
					worse++;
					continue;
				}
				plan->max_wagons = static_cast<uint8_t>(most);
				worse = plan->profit > best ? 0 : worse + 1;
				best = std::max(best, plan->profit);
				result.push_back(*plan);
			}
		}
	}
}

/** How good a plan is in the eyes of the player, compared with others for the same route. */
static int64_t GetStyleValue(const TrainPlan &plan, PlanStyle style)
{
	switch (style) {
		case PlanStyle::Cheapest: return -static_cast<int64_t>(plan.price);
		case PlanStyle::Fastest: return -static_cast<int64_t>(plan.ticks);
		default: return plan.profit;
	}
}

/** Whether one plan is better than another for the same route. */
static bool IsBetter(const TrainPlan &a, const TrainPlan &b, PlanStyle style)
{
	return std::pair(GetStyleValue(a, style), static_cast<int64_t>(a.profit)) > std::pair(GetStyleValue(b, style), static_cast<int64_t>(b.profit));
}

TrainPlanner::TrainPlanner() : data(std::make_unique<Data>()) {}
TrainPlanner::~TrainPlanner() = default;

/**
 * Begin to look for trains.
 * @param style What the player wants.
 * @param track Only look at the track connected to this tile, or \c INVALID_TILE for all.
 */
void TrainPlanner::Start(PlanStyle style, TileIndex track)
{
	this->data = std::make_unique<Data>();
	this->plans.clear();
	this->problem = STR_NULL;
	this->style = style;
	this->data->company = _local_company;
	this->data->wanted_track = track;
	if (!Company::IsValidID(_local_company)) {
		this->problem = STR_TRAIN_PLANNER_NO_COMPANY;
		return;
	}
	this->data->phase = Data::Phase::Scan;
}

/**
 * Find trains for a line that is not built yet, one for each cargo. This is done at once.
 * @param line The line.
 * @param style What the player wants.
 * @return Whether there is any train for it, which may also make a loss.
 */
bool TrainPlanner::PlanLine(const PlannedLine &line, PlanStyle style)
{
	this->data = std::make_unique<Data>();
	this->plans.clear();
	this->problem = STR_NULL;
	this->style = style;
	Data &d = *this->data;
	d.company = _local_company;
	d.line_railtype = line.railtype;
	d.line_cost = line.cost;
	d.line_gap = line.gap;
	d.line_passing = line.passing;
	d.line_section = line.section;
	d.line_end_section = line.end_section;
	d.line_shared_gap = line.shared_gap;
	d.line_shared_percent = line.shared_percent;
	d.trains = std::max<uint>(1, line.trains);
	d.line_others = line.others;
	d.line_free_places = line.free_places;
	d.line_wait = line.wait;
	d.line_single = line.single;
	if (!Company::IsValidID(_local_company)) {
		this->problem = STR_TRAIN_PLANNER_NO_COMPANY;
		return false;
	}

	for (const PlannedStop *planned : {&line.from, &line.to}) {
		Data::Stop stop;
		static_cast<PlannedStop &>(stop) = *planned;
		stop.may_wait = true; // Nobody else uses the line.
		stop.platforms = planned->tracks;
		if (stop.kind == PlannedStop::Kind::Existing) {
			StationTrains trains = CountStationTrains(stop.station);
			stop.waiting_trains = trains.waiting;
			stop.passing_trains = trains.passing;
		}
		d.FillStop(stop);
		d.stops.push_back(std::move(stop));
	}
	auto add_way = [&](size_t from, size_t to, const std::vector<RouteStep> &steps) {
		d.ways[{from, to}] = {steps, line.tiles, RailTypes{line.railtype}, d.stops[to].length};
	};
	add_way(0, 1, line.there);
	add_way(1, 0, line.back);
	d.ChooseRoutes();
	std::erase_if(d.routes, [&](const Data::Route &r) { return !line.cargoes.Test(r.cargo) || (r.from != 0 && !r.both_ways); });
	d.options.assign(d.routes.size(), {});

	for (size_t i = 0; i < d.routes.size(); i++) {
		d.routes[i].depot = line.depot;
		d.Examine(i);
		/* A slow train may be too much for a line that others use, while a fast one still fits. */
		auto fits = [&d](const TrainPlan &plan) { return (d.line_gap == 0 && d.line_passing == 0) || plan.max_trains >= d.trains; };
		if (std::ranges::any_of(d.options[i], fits)) std::erase_if(d.options[i], std::not_fn(fits));
		if (d.options[i].empty()) continue;
		/* The player chose the places, so show a loss as well if there is nothing better. A fast or cheap train is
		 * preferred only among the sensible ones: the line is too expensive for a single wagon. */
		const TrainPlan *best = &*std::ranges::max_element(d.options[i], {}, &TrainPlan::profit);
		Money enough = best->profit > 0 ? best->profit * LINE_PROFIT_PERCENT / 100 : best->profit;
		for (const TrainPlan &plan : d.options[i]) {
			if (plan.profit >= enough && IsBetter(plan, *best, style)) best = &plan;
		}
		this->plans.push_back(*best);
	}
	std::ranges::stable_sort(this->plans, std::greater{}, &TrainPlan::profit);
	if (this->plans.empty()) this->problem = STR_TRAIN_PLANNER_NO_PROFIT;
	return !this->plans.empty();
}

/** Whether everything has been examined. */
bool TrainPlanner::IsReady() const
{
	return this->data->phase == Data::Phase::Done;
}

/**
 * Do some of the work.
 * @param time How long this may take.
 * @return Whether it is done.
 */
bool TrainPlanner::Step(std::chrono::microseconds time)
{
	Data &d = *this->data;
	if (d.phase == Data::Phase::Done) return true;
	if (d.company != _local_company) {
		this->Start(this->style);
		return this->IsReady();
	}

	auto end = std::chrono::steady_clock::now() + time;
	auto stop = [&](StringID reason) {
		this->problem = reason;
		d.phase = Data::Phase::Done;
	};
	/* The game goes on between the steps, so begin again when something that was found is gone. */
	auto is_stale = [&d]() {
		return std::ranges::any_of(d.stops, [](const Data::Stop &s) {
			return (s.kind == PlannedStop::Kind::Existing && !Station::IsValidID(s.station)) || !std::ranges::all_of(s.anchors, IsOwnTrack) ||
				!std::ranges::all_of(s.industries, [](IndustryID id) { return Industry::IsValidID(id); });
		});
	};
	if (is_stale() || (d.phase > Data::Phase::Scan && d.phase < Data::Phase::Ways && !std::ranges::all_of(d.track, IsOwnTrack))) {
		this->Start(this->style, d.wanted_track);
		return false;
	}

	do {
		size_t i = d.progress++;
		auto next = [&d](Data::Phase phase) {
			d.phase = phase;
			d.progress = 0;
		};
		switch (d.phase) {
			case Data::Phase::Scan:
				if (i < Map::SizeY()) {
					d.ScanRow(static_cast<uint>(i));
				} else if (d.track.empty()) {
					stop(STR_TRAIN_PLANNER_NO_TRACK);
				} else {
					next(Data::Phase::Networks);
				}
				break;

			case Data::Phase::Networks:
				if (i < d.track.size()) {
					d.FindNetworks(i);
					break;
				}
				if (d.wanted_track != INVALID_TILE) {
					auto it = d.network.find(d.wanted_track.base());
					if (it == d.network.end()) {
						stop(STR_TRAIN_PLANNER_NO_TRACK_HERE);
						break;
					}
					uint number = it->second;
					std::erase_if(d.track, [&](TileIndex tile) { return d.network[tile.base()] != number; });
				}
				next(Data::Phase::Stops);
				break;

			case Data::Phase::Stops:
				d.FindStops();
				if (d.wanted_track != INVALID_TILE) {
					uint number = d.network[d.wanted_track.base()];
					std::erase_if(d.stops, [number](const Data::Stop &s) { return s.network != number; });
				}
				next(Data::Phase::Places);
				break;

			case Data::Phase::Places:
				if (i < d.track.size()) {
					d.FindPlaces(i);
				} else {
					d.ChoosePlaces();
					next(Data::Phase::Ways);
				}
				break;

			case Data::Phase::Ways:
				if (i < d.stops.size()) {
					d.FindWays(i);
				} else {
					next(Data::Phase::Choose);
				}
				break;

			case Data::Phase::Choose:
				d.ChooseRoutes();
				if (d.routes.empty()) {
					stop(this->data->full ? STR_TRAIN_PLANNER_NO_ROOM : STR_TRAIN_PLANNER_NO_ROUTE);
				} else {
					next(Data::Phase::Examine);
				}
				break;

			case Data::Phase::Examine:
				if (i < d.routes.size()) {
					d.Examine(i);
				} else {
					d.phase = Data::Phase::Done;
					this->MakePlans();
				}
				break;

			case Data::Phase::Done: break;
		}
	} while (d.phase != Data::Phase::Done && std::chrono::steady_clock::now() < end);
	return d.phase == Data::Phase::Done;
}

/** Choose the best train for each route, and sort the result. */
void TrainPlanner::MakePlans()
{
	this->plans.clear();
	for (const std::vector<TrainPlan> &options : this->data->options) {
		const TrainPlan *best = nullptr;
		for (const TrainPlan &plan : options) {
			if (plan.profit > 0 && (best == nullptr || IsBetter(plan, *best, this->style))) best = &plan;
		}
		if (best == nullptr) continue;
		TrainPlan plan = *best;
		/* How much something is needed only matters for the order. */
		int64_t bonus = 100 + std::min(25U, this->data->routes[plan.route].need_percent);
		plan.order_value = this->style == PlanStyle::Cheapest ? -static_cast<int64_t>(plan.price) : static_cast<int64_t>(plan.profit) * bonus / 100;
		this->plans.push_back(plan);
	}
	std::ranges::stable_sort(this->plans, std::greater{}, &TrainPlan::order_value);

	/* Only one suggestion for what is to be loaded; the others can be chosen in the details. */
	std::set<std::pair<size_t, CargoType>> seen;
	std::erase_if(this->plans, [this, &seen](const TrainPlan &p) { return !seen.emplace(this->data->routes[p.route].from, p.cargo).second; });
	if (this->plans.size() > MAX_PLANS) this->plans.resize(MAX_PLANS);
	this->problem = !this->plans.empty() ? STR_NULL : this->data->full ? STR_TRAIN_PLANNER_NO_ROOM : STR_TRAIN_PLANNER_NO_PROFIT;
}

/**
 * Choose something else to look for; what was found can be used again.
 * @param style What the player wants.
 */
void TrainPlanner::SetStyle(PlanStyle style)
{
	this->style = style;
	if (this->IsReady() && !this->data->options.empty()) this->MakePlans();
}

/**
 * Get other possibilities for a part of a plan.
 * @param plan The plan.
 * @param part What should be different.
 * @return The possibilities, best first.
 */
std::vector<TrainPlan> TrainPlanner::GetAlternatives(const TrainPlan &plan, PlanPart part) const
{
	std::vector<TrainPlan> result;
	const Data &d = *this->data;
	if (plan.route >= d.routes.size()) return result;
	const Data::Route &route = d.routes[plan.route];

	auto add_best = [&](const std::vector<TrainPlan> &options, auto &&key) {
		std::map<EngineID, TrainPlan> best;
		for (const TrainPlan &p : options) {
			auto [it, added] = best.try_emplace(key(p), p);
			if (!added && IsBetter(p, it->second, PlanStyle::Profit)) it->second = p;
		}
		for (const auto &[engine, p] : best) result.push_back(p);
	};
	if (part == PlanPart::Engine) {
		add_best(d.options[plan.route], [](const TrainPlan &p) { return p.engine; });
	} else {
		for (size_t i = 0; i < d.routes.size(); i++) {
			const Data::Route &r = d.routes[i];
			if (r.cargo != route.cargo || (part == PlanPart::From ? r.to != route.to : r.from != route.from)) continue;
			add_best(d.options[i], [](const TrainPlan &) { return EngineID::Invalid(); });
		}
	}
	std::ranges::stable_sort(result, std::greater{}, &TrainPlan::profit);
	return result;
}

/**
 * Change the number of wagons of a plan.
 * @param[in,out] plan The plan.
 * @param wagons The new number.
 * @return Whether this is possible.
 */
bool TrainPlanner::ChangeWagons(TrainPlan &plan, uint8_t wagons) const
{
	if (plan.route >= this->data->routes.size() || !IsInsideMM(wagons, 1, plan.max_wagons + 1)) return false;
	const Engine *engine = Engine::GetIfValid(plan.engine), *wagon = Engine::GetIfValid(plan.wagon);
	if (engine == nullptr || wagon == nullptr) return false;
	auto changed = this->data->Evaluate(plan.route, engine, wagon, wagons);
	if (!changed.has_value()) return false;
	changed->max_wagons = plan.max_wagons;
	plan = *changed;
	return true;
}

/** Get the tiles a train will pass, to show them. */
std::vector<TileIndex> TrainPlanner::GetWay(const TrainPlan &plan) const
{
	if (plan.route >= this->data->routes.size()) return {};
	const Data::Route &route = this->data->routes[plan.route];
	auto it = this->data->ways.find({route.from, route.to});
	return it == this->data->ways.end() ? std::vector<TileIndex>{} : it->second.tiles;
}

/** Describe the traffic on the way of a plan, for testing. */
std::string TrainPlanner::Describe(const TrainPlan &plan) const
{
	const Data::Route &route = this->data->routes[plan.route];
	const auto &there = this->data->ways.at({route.from, route.to}), &back = this->data->ways.at({route.to, route.from});
	std::set<TileIndex> tiles(there.tiles.begin(), there.tiles.end());
	uint shared = 0, signals = 0, block = 0, run = 0, longest = 0;
	for (TileIndex tile : back.tiles) {
		bool same = tiles.contains(tile);
		shared += same;
		run = same ? run + 1 : 0;
		longest = std::max(longest, run);
	}
	for (TileIndex tile : there.tiles) {
		if (!IsPlainRailTile(tile) || !HasSignals(tile)) continue;
		signals++;
		for (Track track : GetTrackBits(tile)) block += HasSignalOnTrack(tile, track) && !IsPbsSignal(GetSignalType(tile, track));
	}
	auto count = [](const PlannedStop &stop) {
		std::string result;
		if (stop.kind != PlannedStop::Kind::Existing) return result;
		uint platforms = 0;
		const Station *st = Station::Get(stop.station);
		for (TileIndex tile : st->train_station) {
			if (!st->TileBelongsToRailStation(tile)) continue;
			platforms += !IsCompatibleTrainStationTile(tile - TileOffsByAxis(GetRailStationAxis(tile)), tile);
		}
		result = fmt::format("{} platforms of {}, trains", platforms, stop.length);
		for (const Train *v : Train::Iterate()) {
			if (!v->IsFrontEngine()) continue;
			for (const Order &o : v->Orders()) {
				if (!o.IsType(OT_GOTO_STATION) || o.GetDestination() != stop.station) continue;
				result += fmt::format(" {}{}{}", CeilDiv(v->gcache.cached_total_length, TILE_SIZE), o.IsFullLoadOrder() ? "f" : "", v->cur_speed == 0 && !v->current_order.IsType(OT_LOADING) ? "h" : "");
				break;
			}
		}
		return result;
	};
	const Data::Stop &a = this->data->stops[route.from];
	std::string supply;
	if (a.kind == PlannedStop::Kind::Existing) {
		const GoodsEntry &ge = Station::Get(a.station)->goods[route.cargo];
		uint production = 0;
		for (IndustryID id : a.industries) {
			for (const auto &p : Industry::Get(id)->produced) if (p.cargo == route.cargo) production += p.history[LAST_MONTH].production;
		}
		auto it = this->data->train_capacity.find({a.station, route.cargo});
		supply = fmt::format("free {} production {} used {} room {} waiting {} rating {}", a.free[route.cargo], production, GetMonthlyUsage(ge), it == this->data->train_capacity.end() ? 0 : it->second, ge.AvailableCount(), ToPercent8(ge.rating));
	}
	return supply + fmt::format(" way {}+{} shared {} longest {} signals {} block {} | A {} | B {}", there.tiles.size(), back.tiles.size(), shared, longest, signals, block, count(plan.from), count(plan.to));
}
