/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

/** @file route_planner.cpp Plans new railway lines between two places. */

#include "stdafx.h"

#include <chrono>

#include "cargotype.h"
#include "command_func.h"
#include "company_base.h"
#include "company_func.h"
#include "console_func.h"
#include "core/backup_type.hpp"
#include "engine_base.h"
#include "engine_func.h"
#include "industry.h"
#include "landscape.h"
#include "map_func.h"
#include "rail.h"
#include "rail_cmd.h"
#include "rail_map.h"
#include "road_map.h"
#include "route_planner.h"
#include "settings_type.h"
#include "slope_func.h"
#include "station_func.h"
#include "tile_map.h"
#include "town.h"
#include "track_func.h"
#include "tunnelbridge.h"
#include "tunnelbridge_cmd.h"
#include "tunnelbridge_map.h"

#include "table/strings.h"

#include "safeguards.h"

/** Whether something can be built on a tile without removing anything that matters. */
static bool IsFreeTile(TileIndex tile)
{
	return IsInnerTile(tile) && (IsTileType(tile, TileType::Clear) || IsTileType(tile, TileType::Trees));
}

/** Convert a price so that it fits. */
static uint32_t ToPrice(Money price)
{
	return static_cast<uint32_t>(Clamp<int64_t>(static_cast<int64_t>(price), 1, INT32_MAX));
}

/**
 * Look at the land.
 * @param railtype Type of the rails to be built.
 * @param wanted_speed Speed of the trains.
 */
GameRouteLand::GameRouteLand(RailType railtype, uint wanted_speed) : railtype(railtype), wanted_speed(std::max(1U, wanted_speed)), prices(CeilDiv(Map::Size(), PAGE_SIZE)) {}

uint GameRouteLand::GetWidth() const { return Map::SizeX(); }
uint GameRouteLand::GetHeight() const { return Map::SizeY(); }
uint32_t GameRouteLand::GetFlatPrice() const { return ToPrice(RailBuildCost(this->railtype)); }

std::optional<uint32_t> GameRouteLand::GetTrackPrice(uint32_t cell, Track track)
{
	auto &page = this->prices[cell / PAGE_SIZE];
	if (page == nullptr) page = std::make_unique<Page>();
	uint32_t &price = (*page)[cell % PAGE_SIZE][to_underlying(track)];
	if (price == UNKNOWN) {
		price = IMPOSSIBLE;
		TileIndex tile{cell};
		if (IsFreeTile(tile) || (IsInnerTile(tile) && IsTileType(tile, TileType::Road) && IsDiagonalTrack(track))) {
			CommandCost ret = Command<Commands::BuildRail>::Do({DoCommandFlag::Auto, DoCommandFlag::NoWater}, tile, this->railtype, track, false);
			if (ret.Succeeded()) price = ToPrice(ret.GetCost());
		}
	}
	if (price == IMPOSSIBLE) return std::nullopt;
	return price;
}

int GameRouteLand::GetEdgeHeight(uint32_t cell, DiagDirection side)
{
	/* The height of a tile is that of its northern corner. Tiles at the edge of the map are never used. */
	uint x = TileX(TileIndex{cell}), y = TileY(TileIndex{cell});
	auto height = [](uint x, uint y) { return static_cast<int>(TileHeight(TileXY(std::min(x, Map::MaxX()), std::min(y, Map::MaxY())))); };
	switch (side) {
		case DiagDirection::NE: return std::max(height(x, y), height(x, y + 1));
		case DiagDirection::SE: return std::max(height(x, y + 1), height(x + 1, y + 1));
		case DiagDirection::SW: return std::max(height(x + 1, y), height(x + 1, y + 1));
		case DiagDirection::NW: return std::max(height(x, y), height(x + 1, y));
		default: NOT_REACHED();
	}
}

/**
 * Choose the type of a bridge: the cheapest that is fast enough, or else the fastest.
 * @param length Length without the ends.
 * @return The type, or \c std::nullopt if there is none for this length.
 */
std::optional<BridgeType> GameRouteLand::GetBridgeType(uint length) const
{
	std::optional<BridgeType> best;
	auto is_better = [&](const BridgeSpec *a, const BridgeSpec *b) {
		uint speed_a = std::min<uint>(a->speed, this->wanted_speed), speed_b = std::min<uint>(b->speed, this->wanted_speed);
		return speed_a != speed_b ? speed_a > speed_b : a->price < b->price;
	};
	for (BridgeType type = 0; type < MAX_BRIDGES; type++) {
		if (CheckBridgeAvailability(type, length).Failed()) continue;
		if (!best.has_value() || is_better(GetBridgeSpec(type), GetBridgeSpec(*best))) best = type;
	}
	return best;
}

std::span<const RouteSpan> GameRouteLand::GetBridges(uint32_t cell, DiagDirection dir)
{
	auto [it, is_new] = this->bridges.try_emplace(cell << 2 | to_underlying(dir));
	std::vector<RouteSpan> &result = it->second;
	TileIndex start{cell};
	if (!is_new || !IsFreeTile(start)) return result;

	/* Only where normal track is no good. */
	int level = this->GetEdgeHeight(cell, ReverseDiagDir(dir));
	TileIndexDiff diff = TileOffsByDiagDir(dir);
	TileIndex next = start + diff;
	if (!IsInnerTile(next)) return result;
	bool lower = std::min(this->GetEdgeHeight(cell, dir), this->GetEdgeHeight(next.base(), dir)) < level;
	if (!lower && this->GetTrackPrice(next.base(), DiagDirToDiagTrack(dir)).has_value()) return result;

	uint max_length = _settings_game.construction.max_bridge_length;
	uint length = 0; // Without the ends.
	for (TileIndex end = next; length <= max_length && IsInnerTile(end) && result.size() < MAX_BRIDGE_ENDS; end += diff, length++) {
		/* The bridge is one level above its ends. */
		int height = this->GetEdgeHeight(end.base(), dir);
		if (height > level + 1) break;
		if (length == 0 || height != level || !IsFreeTile(end)) continue;
		auto type = this->GetBridgeType(length);
		if (!type.has_value()) continue;
		CommandCost ret = Command<Commands::BuildBridge>::Do({DoCommandFlag::Auto, DoCommandFlag::NoWater}, end, start, TransportType::Rail, *type, this->railtype, INVALID_ROADTYPE);
		if (ret.Failed()) continue;
		uint speed = std::min<uint>(GetBridgeSpec(*type)->speed, this->wanted_speed);
		result.push_back({end.base(), ToPrice(ret.GetCost()), static_cast<uint16_t>(std::min(1000U, this->wanted_speed * 100 / std::max(1U, speed)))});
	}
	return result;
}

std::optional<RouteSpan> GameRouteLand::GetTunnel(uint32_t cell, DiagDirection dir)
{
	TileIndex start{cell};
	if (!IsFreeTile(start)) return std::nullopt;
	Slope slope = GetTileSlope(start);
	if (slope != InclinedSlope(dir)) return std::nullopt;

	auto [it, is_new] = this->tunnels.try_emplace(cell << 2 | to_underlying(dir));
	if (!is_new) return it->second;

	CommandCost ret = Command<Commands::BuildTunnel>::Do({DoCommandFlag::Auto}, start, TransportType::Rail, this->railtype, INVALID_ROADTYPE);
	TileIndex end = _build_tunnel_endtile;
	/* The command would change the land at the other end if needed. */
	if (ret.Failed() || end == INVALID_TILE || !IsFreeTile(end) || GetTileSlope(end) != ComplementSlope(slope)) return std::nullopt;
	it->second = RouteSpan{end.base(), ToPrice(ret.GetCost()), 100};
	return it->second;
}

/** Get what is at a tile, if the player can choose it. */
/* static */ RoutePlanner::Place RoutePlanner::GetPlace(TileIndex tile, bool load)
{
	Place place;
	if (!IsValidTile(tile)) return place;
	if (IsTileType(tile, TileType::Industry)) {
		const Industry *ind = Industry::GetByTile(tile);
		place.industry = ind->index;
		place.area = ind->location;
		for (const CargoSpec *cs : CargoSpec::Iterate()) {
			if (load ? ind->IsCargoProduced(cs->Index()) : ind->IsCargoAccepted(cs->Index())) place.cargoes.Set(cs->Index());
		}
	} else if (IsTileType(tile, TileType::House)) {
		const Town *t = Town::GetByTile(tile);
		place.town = t->index;
		uint radius = Clamp(IntSqrt(t->cache.num_houses), 3U, 15U);
		place.area = TileArea(t->xy, 1, 1).Expand(radius);
		if (load) {
			for (TownProductionEffect effect : {TownProductionEffect::Passengers, TownProductionEffect::Mail}) {
				for (const CargoSpec *cs : CargoSpec::town_production_cargoes[effect]) place.cargoes.Set(cs->Index());
			}
		} else {
			/* What houses want depends on the place, so that is found out for each platform. */
			for (const CargoSpec *cs : CargoSpec::Iterate()) place.cargoes.Set(cs->Index());
		}
	}
	return place;
}

/**
 * Find something the player can choose. It is hard to hit a small thing with a finger, so look a bit around as well.
 * @param tile What was touched.
 * @param load Whether it is the place to load.
 * @return A tile of the closest place, or \c INVALID_TILE.
 */
/* static */ TileIndex RoutePlanner::FindPlace(TileIndex tile, bool load)
{
	static constexpr uint REACH = 2;
	TileIndex best = INVALID_TILE;
	for (TileIndex t : TileArea(tile, 1, 1).Expand(REACH)) {
		if (best != INVALID_TILE && DistanceManhattan(t, tile) >= DistanceManhattan(best, tile)) continue;
		if (GetPlace(t, load).cargoes.Any()) best = t;
	}
	return best;
}

/**
 * Get the industries that want something from a place, to mark them.
 * @param from Tile of the place to load.
 * @return Their tiles, for SetViewportPlannedTiles.
 */
/* static */ std::map<TileIndex, bool> RoutePlanner::GetMatchingPlaces(TileIndex from)
{
	std::map<TileIndex, bool> tiles;
	Place place = GetPlace(from, true);
	for (const Industry *ind : Industry::Iterate()) {
		bool wanted = false;
		for (CargoType cargo : place.cargoes) wanted |= ind->IsCargoAccepted(cargo);
		if (!wanted || ind->index == place.industry) continue;
		/* Buildings hide what is below them, so also mark the tiles around. */
		for (TileIndex tile : TileArea(ind->location).Expand(1)) tiles[tile] = true;
	}
	return tiles;
}

/** Get how to choose the train. */
PlanStyle RoutePlanner::GetStyle() const
{
	uint sum = this->weights.shortest + this->weights.fastest + this->weights.cheapest;
	if (this->weights.cheapest * 2U > sum) return PlanStyle::Cheapest;
	if (this->weights.fastest * 2U > sum) return PlanStyle::Fastest;
	return PlanStyle::Profit;
}

/**
 * Choose the type of the track: the cheapest if that is most important, otherwise the one with the fastest engine.
 * @return Whether there is any with trains on sale.
 */
bool RoutePlanner::ChooseRailType()
{
	bool cheap = this->GetStyle() == PlanStyle::Cheapest;
	RailType best = INVALID_RAILTYPE;
	uint best_speed = 0;
	for (RailType rt : GetRailTypes(false)) {
		if (!HasRailTypeAvail(_local_company, rt)) continue;
		uint speed = 0;
		bool wagon = false;
		for (const Engine *e : Engine::IterateType(VehicleType::Train)) {
			if (!IsEngineBuildable(e->index, VehicleType::Train, _local_company)) continue;
			const RailVehicleInfo &rvi = e->VehInfo<RailVehicleInfo>();
			if (rvi.railveh_type == RailVehicleType::Wagon) {
				wagon |= IsCompatibleRail(rvi.railtypes, rt);
			} else if (HasPowerOnRail(rvi.railtypes, rt)) {
				speed = std::max(speed, e->GetDisplayMaxSpeed());
			}
		}
		if (!wagon || speed == 0) continue;
		bool better = best == INVALID_RAILTYPE || (cheap ? RailBuildCost(rt) < RailBuildCost(best) : std::pair(speed, RailBuildCost(best)) > std::pair(best_speed, RailBuildCost(rt)));
		if (!better) continue;
		best = rt;
		best_speed = speed;
	}
	if (best == INVALID_RAILTYPE) return false;
	if (best != this->railtype) {
		this->railtype = best;
		this->land = std::make_unique<GameRouteLand>(best, best_speed);
		for (auto &list : this->platforms) list.clear();
	}
	return true;
}

/** Find good platforms near a place. */
void RoutePlanner::FindPlatforms(size_t index)
{
	const Place &place = this->places[index], &other = this->places[1 - index];
	uint radius = _settings_game.station.modified_catchment ? CA_TRAIN : CA_UNMODIFIED;
	auto middle = [](const TileArea &area) { return TileAddXY(area.tile, area.w / 2, area.h / 2); };
	TileIndex goal = middle(other.area);

	struct Found {
		int64_t score; ///< Lower is better.
		uint amount; ///< How much is produced or accepted there.
		PlannedStop stop; ///< The platform.
	};
	std::vector<Found> found;
	for (uint8_t length = LENGTH; length >= MIN_LENGTH && found.empty(); length--) {
		for (TileIndex tile : TileArea(place.area).Expand(radius + length)) {
			if (!IsFreeTile(tile)) continue;
			for (Axis axis : {Axis::X, Axis::Y}) {
				PlannedStop stop;
				stop.kind = PlannedStop::Kind::LineEnd;
				stop.tile = tile;
				stop.axis = axis;
				stop.length = length;
				stop.industry = place.industry;
				stop.town = place.town;
				TileArea area = axis == Axis::X ? TileArea(tile, length, 1) : TileArea(tile, 1, length);
				TileIndex last = TileAddWrap(tile, area.w - 1, area.h - 1);
				if (last == INVALID_TILE || !IsInnerTile(last)) continue;

				/* The industry itself has to be reached, not another one. */
				if (place.industry != IndustryID::Invalid()) {
					bool near = false;
					for (TileIndex t : TileArea(area).Expand(radius)) near |= IsTileType(t, TileType::Industry) && GetIndustryIndex(t) == place.industry;
					if (!near) continue;
				}
				/* The same for a town, when there is another one next to it. */
				if (place.town != TownID::Invalid()) {
					int houses = 0;
					for (TileIndex t : TileArea(area).Expand(radius)) {
						if (IsTileType(t, TileType::House)) houses += GetTownIndex(t) == place.town ? 1 : -1;
					}
					if (houses <= 0) continue;
				}
				CommandCost cost = CheckPlannedStop(stop, this->railtype);
				if (cost.Failed()) continue;
				stop.cost = cost.GetCost();

				/* Where the most houses are served is worth a longer line. */
				CargoArray amounts = index == 0 ? GetProductionAroundTiles(area.tile, area.w, area.h, radius) : GetAcceptanceAroundTiles(area.tile, area.w, area.h, radius).first;
				uint most = 0;
				for (CargoType cargo : this->cargoes) {
					if (amounts[cargo] >= (index == 0 ? 1U : 8U)) most = std::max(most, amounts[cargo]);
				}
				if (most == 0) continue;
				int64_t score = DistanceManhattan(middle(area), goal) + static_cast<int64_t>(stop.cost) / this->land->GetFlatPrice() / 4;
				if (place.town != TownID::Invalid()) score -= std::min(most, 400U) / 4;
				found.push_back({score, most, stop});
			}
		}
	}
	if (place.town != TownID::Invalid() && !found.empty()) {
		/* The search would take the edge of the town, where hardly anybody lives. */
		uint best = std::ranges::max(found, {}, &Found::amount).amount;
		std::erase_if(found, [best](const Found &f) { return f.amount * 2 < best; });
	}
	std::ranges::stable_sort(found, {}, &Found::score);

	std::vector<PlannedStop> &result = this->platforms[index];
	for (const auto &[score, amount, stop] : found) {
		if (result.size() >= MAX_PLATFORMS) break;
		if (std::ranges::any_of(result, [&stop](const PlannedStop &r) { return r.axis == stop.axis && DistanceManhattan(r.tile, stop.tile) < 4; })) continue;
		result.push_back(stop);
	}
}

/**
 * Begin to plan a line.
 * @param from Tile of the place to load.
 * @param to Tile of the place to unload.
 * @param weights What is important.
 * @param pins Tiles the line has to go through.
 */
void RoutePlanner::Start(TileIndex from, TileIndex to, RouteWeights weights, std::vector<uint32_t> pins)
{
	*this = {};
	if (!Company::IsValidID(_local_company)) {
		this->problem = STR_TRAIN_PLANNER_NO_COMPANY;
		return;
	}
	this->places[0] = this->GetPlace(from, true);
	this->places[1] = this->GetPlace(to, false);
	for (const Place &place : this->places) {
		if (place.area.w == 0) {
			this->problem = STR_ROUTE_PLANNER_NO_PLACE;
			return;
		}
	}
	if (this->places[0].industry == this->places[1].industry && this->places[0].town == this->places[1].town) {
		this->problem = STR_ROUTE_PLANNER_SAME_PLACE;
		return;
	}
	this->cargoes = this->places[0].cargoes & this->places[1].cargoes;
	if (this->cargoes.None()) {
		this->problem = STR_ROUTE_PLANNER_NO_CARGO;
		return;
	}
	this->Change(weights, std::move(pins));
}

/**
 * Plan again between the same places.
 * @param weights What is important.
 * @param pins Tiles the line has to go through.
 */
void RoutePlanner::Change(RouteWeights weights, std::vector<uint32_t> pins)
{
	if (this->cargoes.None()) return;
	this->weights = weights;
	this->pins = std::move(pins);
	this->plan.reset();
	this->problem = STR_NULL;

	AutoRestoreBackup cur_company(_current_company, _local_company);
	if (!this->ChooseRailType()) {
		this->problem = STR_ROUTE_PLANNER_NO_TRAIN;
		return;
	}
	for (size_t i : {0, 1}) {
		if (this->platforms[i].empty()) this->FindPlatforms(i);
		if (this->platforms[i].empty()) {
			this->problem = STR_ROUTE_PLANNER_NO_PLATFORM;
			return;
		}
	}
	this->attempt = 0;
	this->StartSearch(this->weights);
}

/**
 * The search only knows the price of the track, but a longer line also needs more wagons. So for the lowest price
 * look for these lines as well, and compare them including their trains.
 */
static constexpr RouteWeights CHEAP_WEIGHTS[] = {{0, 0, 1}, {1, 0, 2}, {0, 1, 2}, {1, 1, 1}};

/**
 * Look for the line.
 * @param weights What is important.
 */
void RoutePlanner::StartSearch(RouteWeights weights)
{
	/* Each platform has two ends; #Finish relies on the order. */
	std::vector<RouteEnd> ends[2];
	for (size_t i : {0, 1}) {
		for (const PlannedStop &stop : this->platforms[i]) {
			DiagDirection along = AxisToDiagDir(stop.axis);
			TileIndex first = stop.tile, last = stop.tile + TileOffsByDiagDir(along) * (stop.length - 1);
			uint32_t price = ToPrice(stop.cost);
			/* The line begins at the far end of the first platform, and arrives at the near end of the other. */
			ends[i].push_back({(i == 0 ? last : first).base(), along, price, stop.length});
			ends[i].push_back({(i == 0 ? first : last).base(), ReverseDiagDir(along), price, stop.length});
		}
	}
	this->search = std::make_unique<RouteSearch>(*this->land, weights, std::move(ends[0]), std::move(ends[1]), this->pins);
}

/**
 * Do some of the work.
 * @param time How long this may take.
 * @return Whether it is done.
 */
bool RoutePlanner::Step(std::chrono::microseconds time)
{
	if (this->search == nullptr) return true;
	AutoRestoreBackup cur_company(_current_company, _local_company);
	auto end = std::chrono::steady_clock::now() + time;
	RouteStatus status;
	do {
		status = this->search->Step(200);
	} while (status == RouteStatus::Searching && std::chrono::steady_clock::now() < end);

	switch (status) {
		case RouteStatus::Searching: return false;
		case RouteStatus::Found: {
			std::optional<RoutePlan> other = std::move(this->plan);
			std::unique_ptr<TrainPlanner> other_trains = std::move(this->trains);
			this->plan.reset();
			this->Finish();
			if (other.has_value() && (!this->plan.has_value() || other->trains.front().price <= this->plan->trains.front().price)) {
				this->plan = std::move(other);
				this->trains = std::move(other_trains);
			}
			if (this->plan.has_value()) this->problem = STR_NULL;
			if (this->IsOnlyCheap() && ++this->attempt < std::size(CHEAP_WEIGHTS)) {
				this->StartSearch(CHEAP_WEIGHTS[this->attempt]);
				return false;
			}
			break;
		}
		case RouteStatus::NoWay: this->problem = STR_ROUTE_PLANNER_NO_WAY; break;
		case RouteStatus::TooFar: this->problem = STR_ROUTE_PLANNER_TOO_FAR; break;
	}
	this->search.reset();
	return true;
}

/** Find room for a depot beside the line, as close to the first platform as possible. */
PlannedDepot RoutePlanner::FindDepot(const PlannedTrack &track) const
{
	std::set<TileIndex> used;
	for (const RoutePiece &piece : track.pieces) {
		for (TileIndex tile : TileArea(TileIndex{piece.cell}, TileIndex{piece.end})) used.insert(tile);
	}
	const RouteResult &line = this->search->GetResult();
	for (const PlannedStop &stop : {this->platforms[0][line.from / 2], this->platforms[1][line.to / 2]}) {
		for (TileIndex tile : stop.axis == Axis::X ? TileArea(stop.tile, stop.length, 1) : TileArea(stop.tile, 1, stop.length)) used.insert(tile);
	}

	auto try_depot = [&](TileIndex tile, DiagDirection dir, bool straight) -> std::optional<PlannedDepot> {
		PlannedDepot depot{tile - TileOffsByDiagDir(dir), tile, dir, 0, straight};
		if (!IsFreeTile(depot.tile) || used.contains(depot.tile)) return std::nullopt;
		CommandCost cost = CheckPlannedDepot(depot, track.railtype);
		if (cost.Failed()) return std::nullopt;
		depot.cost = cost.GetCost();
		return depot;
	};

	for (size_t i = 0; i < track.pieces.size(); i++) {
		const RoutePiece &piece = track.pieces[i];
		TileIndex tile{piece.cell};
		if (piece.kind != RoutePieceKind::Track || !IsDiagonalTrackdir(piece.trackdir) || !IsFreeTile(tile) || GetTileSlope(tile) != SLOPE_FLAT) continue;
		/* Otherwise the way out of the depot would have a turn of 90 degrees. */
		if (i > 0 && track.pieces[i - 1].trackdir != piece.trackdir) continue;
		if (i + 1 < track.pieces.size() && track.pieces[i + 1].trackdir != piece.trackdir) continue;

		DiagDirection along = TrackdirToExitdir(piece.trackdir);
		for (DiagDirDiff side : {DiagDirDiff::Right90, DiagDirDiff::Left90}) {
			if (auto depot = try_depot(tile, ChangeDiagDir(along, side), false); depot.has_value()) return *depot;
		}
	}

	/* A line that is diagonal all the way: join it straight on, in one of the directions. The train turns around at the
	 * platform. It leaves the tile along its axis, so the next piece is never at 90 degrees. */
	for (const RoutePiece &piece : track.pieces) {
		TileIndex tile{piece.cell};
		if (piece.kind != RoutePieceKind::Track || IsDiagonalTrackdir(piece.trackdir) || !IsFreeTile(tile) || GetTileSlope(tile) != SLOPE_FLAT) continue;
		for (Trackdir td : {ReverseTrackdir(piece.trackdir), piece.trackdir}) {
			if (auto depot = try_depot(tile, TrackdirToExitdir(td), true); depot.has_value()) return *depot;
		}
	}
	return {};
}

/** Add the train to the line that was found. */
void RoutePlanner::Finish()
{
	const RouteResult &line = this->search->GetResult();
	RoutePlan result;
	result.length = line.length;
	result.track.railtype = this->railtype;
	result.track.pieces = line.pieces;

	PlannedLine planned;
	planned.railtype = this->railtype;
	planned.from = this->platforms[0][line.from / 2];
	planned.to = this->platforms[1][line.to / 2];
	planned.cargoes = this->cargoes;

	/* Trains go over it in both directions. */
	const RailTypeInfo *rti = GetRailTypeInfo(this->railtype);
	auto add = [&](std::vector<WayPiece> &way, Trackdir td, int climb, uint speed, uint inside) {
		uint limit = rti->max_speed == 0 ? speed : speed == 0 ? rti->max_speed : std::min<uint>(rti->max_speed, speed);
		way.push_back({TrackdirToDirection(td), static_cast<int8_t>(climb), static_cast<uint16_t>(limit), rti->curve_speed, inside});
	};
	std::vector<WayPiece> there, back;
	auto platform = [&](size_t i, size_t index) {
		DiagDirection dir = AxisToDiagDir(this->platforms[i][index / 2].axis);
		return DiagDirToDiagTrackdir(index % 2 == 0 ? dir : ReverseDiagDir(dir));
	};
	add(there, platform(0, line.from), 0, 0, 0);
	add(back, ReverseTrackdir(platform(1, line.to)), 0, 0, 0);
	auto add_piece = [&](std::vector<WayPiece> &way, const RoutePiece &piece, Trackdir td, int climb) {
		if (piece.kind == RoutePieceKind::Track) {
			add(way, td, climb, 0, 0);
			return;
		}
		uint inside = DistanceManhattan(TileIndex{piece.cell}, TileIndex{piece.end}) - 1;
		uint speed = 0;
		if (piece.kind == RoutePieceKind::Bridge) speed = GetBridgeSpec(*this->land->GetBridgeType(inside))->speed;
		add(way, td, 0, speed, inside);
		add(way, td, 0, speed, 0);
	};
	for (const RoutePiece &piece : line.pieces) {
		uint length = DistanceManhattan(TileIndex{piece.cell}, TileIndex{piece.end});
		result.track.bridges.push_back(piece.kind == RoutePieceKind::Bridge ? *this->land->GetBridgeType(length - 1) : BridgeType{0});
		add_piece(there, piece, piece.trackdir, piece.climb);
		planned.cost += piece.price;
		planned.tiles.push_back(TileIndex{piece.cell});
		if (piece.end != piece.cell) planned.tiles.push_back(TileIndex{piece.end});
	}
	for (auto it = line.pieces.rbegin(); it != line.pieces.rend(); ++it) add_piece(back, *it, ReverseTrackdir(it->trackdir), -it->climb);
	add(there, platform(1, line.to), 0, 0, 0);
	add(back, ReverseTrackdir(platform(0, line.from)), 0, 0, 0);
	planned.there = MakeRouteSteps(there);
	planned.back = MakeRouteSteps(back);

	planned.depot = this->FindDepot(result.track);
	if (planned.depot.tile == INVALID_TILE) {
		this->problem = STR_ROUTE_PLANNER_NO_DEPOT;
		return;
	}
	this->trains = std::make_unique<TrainPlanner>();
	if (!this->trains->PlanLine(planned, this->GetStyle())) {
		this->problem = STR_ROUTE_PLANNER_NO_TRAIN;
		return;
	}
	result.trains.assign(this->trains->GetPlans().begin(), this->trains->GetPlans().end());
	this->plan = std::move(result);
}

/**
 * Test whether the track of a new line can be built, and what it costs.
 * @param track The track.
 * @return The cost or an error.
 */
CommandCost CheckPlannedTrack(const PlannedTrack &track)
{
	AutoRestoreBackup cur_company(_current_company, _local_company);
	DoCommandFlags flags{DoCommandFlag::Auto, DoCommandFlag::NoWater};
	CommandCost total(ExpensesType::Construction);
	for (size_t i = 0; i < track.pieces.size(); i++) {
		const RoutePiece &piece = track.pieces[i];
		TileIndex tile{piece.cell}, end{piece.end};
		CommandCost ret;
		switch (piece.kind) {
			case RoutePieceKind::Track:
				/* Something else was built here since. */
				if (!IsFreeTile(tile) && !IsTileType(tile, TileType::Road)) return CMD_ERROR;
				ret = Command<Commands::BuildRail>::Do(flags, tile, track.railtype, TrackdirToTrack(piece.trackdir), false);
				break;
			case RoutePieceKind::Bridge:
				if (!IsFreeTile(tile) || !IsFreeTile(end)) return CMD_ERROR;
				ret = Command<Commands::BuildBridge>::Do(flags, end, tile, TransportType::Rail, track.bridges[i], track.railtype, INVALID_ROADTYPE);
				break;
			case RoutePieceKind::Tunnel:
				if (!IsFreeTile(tile) || !IsFreeTile(end)) return CMD_ERROR;
				ret = Command<Commands::BuildTunnel>::Do(DoCommandFlag::Auto, tile, TransportType::Rail, track.railtype, INVALID_ROADTYPE);
				if (ret.Succeeded() && _build_tunnel_endtile != end) return CMD_ERROR;
				break;
		}
		if (ret.Failed()) return ret;
		total.AddCost(ret.GetCost());
	}
	return total;
}

/** Whether all of the track of a new line is there. */
bool IsPlannedTrackBuilt(const PlannedTrack &track)
{
	return std::ranges::all_of(track.pieces, [](const RoutePiece &piece) {
		TileIndex tile{piece.cell}, end{piece.end};
		if (!IsTileOwner(tile, _local_company) && !IsTileType(tile, TileType::Road)) return false;
		if (piece.kind != RoutePieceKind::Track) return IsTileType(tile, TileType::TunnelBridge) && GetOtherTunnelBridgeEnd(tile) == end;
		return IsLevelCrossingTile(tile) || (IsPlainRailTile(tile) && HasTrack(tile, TrackdirToTrack(piece.trackdir)));
	});
}

/**
 * Search for a line between two tiles and print it, for testing. Each tile is used as a platform in all directions.
 * @param from The first tile.
 * @param to The last tile.
 * @param weights What is important.
 */
void ConsoleFindRoute(TileIndex from, TileIndex to, RouteWeights weights)
{
	/* Without a screen there is no local company, so use the first one. */
	CompanyID company = _local_company;
	if (!Company::IsValidID(company) && Company::GetNumItems() > 0) company = (*Company::Iterate().begin())->index;
	if (!Company::IsValidID(company)) {
		IConsolePrint(CC_ERROR, "This needs a company.");
		return;
	}
	AutoRestoreBackup cur_company(_current_company, company);

	RailType railtype = INVALID_RAILTYPE;
	uint speed = 0;
	for (const Engine *e : Engine::IterateType(VehicleType::Train)) {
		if (!IsEngineBuildable(e->index, VehicleType::Train, company) || e->VehInfo<RailVehicleInfo>().railveh_type == RailVehicleType::Wagon) continue;
		if (e->GetDisplayMaxSpeed() <= speed) continue;
		for (RailType rt : e->VehInfo<RailVehicleInfo>().railtypes) {
			if (!HasRailTypeAvail(company, rt)) continue;
			railtype = rt;
			speed = e->GetDisplayMaxSpeed();
			break;
		}
	}
	if (railtype == INVALID_RAILTYPE) {
		IConsolePrint(CC_ERROR, "There are no trains on sale.");
		return;
	}

	std::vector<RouteEnd> starts, ends;
	for (DiagDirection dir = DiagDirection::Begin; dir < DiagDirection::End; dir++) {
		starts.push_back({from.base(), dir});
		ends.push_back({to.base(), dir});
	}

	GameRouteLand land(railtype, speed);
	for (const char *name : {"first", "again"}) {
		auto begin = std::chrono::steady_clock::now();
		RouteSearch search(land, weights, starts, ends);
		RouteStatus status;
		do {
			status = search.Step(1000);
		} while (status == RouteStatus::Searching);
		auto time = std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now() - begin);

		const RouteResult &result = search.GetResult();
		auto count = [&](RoutePieceKind kind) { return std::ranges::count(result.pieces, kind, &RoutePiece::kind); };
		IConsolePrint(CC_DEFAULT, "ROUTE {} status {} distance {} pieces {} length {} time {} price {} flat {} bridges {} tunnels {} visited {} us {}", name, to_underlying(status), DistanceManhattan(from, to),
			result.pieces.size(), result.length, result.time, result.price, land.GetFlatPrice(), count(RoutePieceKind::Bridge), count(RoutePieceKind::Tunnel), search.GetVisited(), time.count());
	}
}
