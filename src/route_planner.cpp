/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

/** @file route_planner.cpp Plans new railway lines between two places. */

#include "stdafx.h"

#include <chrono>
#include <ranges>
#include <utility>

#include "bridge_map.h"
#include "rail_design_build.h"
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
#include "train.h"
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

/** Whether new track can go straight over other track: not where trains wait for a signal, they would stand in the way. */
bool GameRouteLand::CanCross(TileIndex tile, Track track)
{
	if (this->banned.contains(tile.base())) return false;
	if (!IsDiagonalTrack(track) || !GetTrackBits(tile).Test(track == Track::X ? Track::Y : Track::X)) return true;
	if (this->crossings == RouteCrossings::Apart) return false;
	if (this->use != TrackUse::OneWay) return true;
	auto [it, is_new] = this->waiting.try_emplace(tile.base());
	if (is_new) it->second = this->own->IsWaitingPlace(tile, RoutePlanner::LENGTH);
	return !it->second;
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
	if (this->taken.contains(cell)) return std::nullopt;
	if (TileIndex tile{cell}; IsTileType(tile, TileType::Railway)) {
		/* Connect to other track, or cross it. */
		if (this->own == nullptr || this->own->GetUse(tile) != this->use || !this->own->CanConnect(tile) || GetTrackBits(tile).Test(track) || !this->CanCross(tile, track)) return std::nullopt;
		CommandCost ret = Command<Commands::BuildRail>::Do({DoCommandFlag::Auto, DoCommandFlag::NoWater}, tile, this->railtype, track, false);
		if (ret.Failed()) return std::nullopt;
		return ToPrice(ret.GetCost());
	}
	if (auto it = this->fresh.find(cell); it != this->fresh.end() && (TrackdirToTrack(it->second) == track || GetTileSlope(TileIndex{cell}) != SLOPE_FLAT)) return std::nullopt;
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

uint32_t GameRouteLand::GetDislike(uint32_t cell)
{
	/* Only decides between ways that are about as good. */
	static constexpr uint32_t APART = 15;
	static constexpr uint32_t JOIN = 150; // Trains may have to wait there.
	static constexpr uint32_t ROOM = 300; // For more platforms later.
	return (this->room.contains(cell) ? ROOM : 0) + (this->beside.empty() || this->beside.contains(cell) ? 0 : APART) + (IsTileType(TileIndex{cell}, TileType::Railway) ? JOIN : 0);
}

/**
 * Let the line use track that is there already.
 * @param own The track, or \c nullptr for none of it.
 * @param use What kind of it.
 * @param reuse How much, up to 100.
 */
void GameRouteLand::SetReuse(const OwnTrack *own, TrackUse use, uint8_t reuse)
{
	this->own = own;
	this->use = use;
	this->waiting.clear();
	this->reuse_percent = own == nullptr ? 100 : 100 - std::min<uint32_t>(reuse, 100) * 8 / 10;
	this->bridges.clear();
}

/** Let the way back use a part of the way there. */
void GameRouteLand::AllowBack(std::span<const RoutePiece> pieces)
{
	for (const RoutePiece &piece : pieces) {
		if (piece.kind == RoutePieceKind::Track) {
			this->fresh[piece.cell] = ReverseTrackdir(piece.trackdir);
		} else {
			this->Take(TileArea(TileIndex{piece.cell}, TileIndex{piece.end}), false);
			this->fresh_spans[piece.end] = {piece.cell, 0, 100, piece.kind};
		}
	}
	this->bridges.clear();
	this->tunnels.clear();
}

/** Mark the new pieces that are on a tile with other track. */
void GameRouteLand::FindJoins(RouteResult &result) const
{
	for (RoutePiece &piece : result.pieces) {
		piece.joins = !piece.reused && piece.kind == RoutePieceKind::Track && (IsTileType(TileIndex{piece.cell}, TileType::Railway) || this->fresh.contains(piece.cell));
	}
}

bool GameRouteLand::CanReuse(uint32_t cell, Trackdir td)
{
	if (auto it = this->fresh.find(cell); it != this->fresh.end() && it->second == td) return true;
	TileIndex tile{cell};
	if (this->own == nullptr || IsTileType(tile, TileType::Station) || IsTileType(tile, TileType::TunnelBridge)) return false;
	return this->own->GetUse(tile) == this->use && this->own->CanFollow(tile, td) && !this->forbidden.contains({tile, td});
}

std::optional<RouteSpan> GameRouteLand::GetReusedSpan(uint32_t cell, DiagDirection dir)
{
	TileIndex tile{cell};
	if (auto it = this->fresh_spans.find(cell); it != this->fresh_spans.end() && DiagdirBetweenTiles(tile, TileIndex{it->second.end}) == dir) return it->second;
	if (this->own == nullptr || !IsTileType(tile, TileType::TunnelBridge) || GetTunnelBridgeDirection(tile) != dir) return std::nullopt;
	if (this->own->GetUse(tile) != this->use || !this->own->CanFollow(tile, DiagDirToDiagTrackdir(dir)) || this->forbidden.contains({tile, DiagDirToDiagTrackdir(dir)})) return std::nullopt;
	RouteSpan span{GetOtherTunnelBridgeEnd(tile).base(), 0, 100, IsTunnel(tile) ? RoutePieceKind::Tunnel : RoutePieceKind::Bridge};
	if (IsBridge(tile)) {
		uint speed = std::min<uint>(GetBridgeSpec(::GetBridgeType(tile))->speed, this->wanted_speed);
		span.slowness = static_cast<uint16_t>(std::min(1000U, this->wanted_speed * 100 / std::max(1U, speed)));
	}
	return span;
}

/** Whether something can be built on a tile, which is not needed for another part of the line. */
bool GameRouteLand::IsFree(TileIndex tile) const
{
	return IsFreeTile(tile) && !this->taken.contains(tile.base()) && !this->fresh.contains(tile.base());
}

void GameRouteLand::ClearTaken()
{
	this->taken.clear();
	this->taken_tunnels.clear();
	this->beside.clear();
	this->fresh.clear();
	this->fresh_spans.clear();
	this->bridges.clear();
	this->tunnels.clear();
}

/**
 * Keep the line away from some tiles.
 * @param area The tiles.
 * @param pass_over Whether bridges can pass over them.
 */
void GameRouteLand::Take(TileArea area, bool pass_over)
{
	for (TileIndex tile : area) {
		auto [it, is_new] = this->taken.try_emplace(tile.base(), pass_over);
		if (!is_new) it->second &= pass_over;
	}
	this->bridges.clear();
	this->tunnels.clear();
}

/**
 * Keep the line away from another track, which is not built yet.
 * @param pieces The track.
 * @param stay_beside Whether to prefer tiles close to it.
 */
void GameRouteLand::TakeLine(std::span<const RoutePiece> pieces, bool stay_beside)
{
	for (const RoutePiece &piece : pieces) {
		TileIndex first{piece.cell}, last{piece.end};
		if (piece.reused) {
			/* It is not in the way of anything new. */
		} else if (piece.kind == RoutePieceKind::Tunnel) {
			this->Take(TileArea(first, 1, 1), false);
			this->Take(TileArea(last, 1, 1), false);
			this->taken_tunnels.emplace_back(first, last);
		} else {
			this->Take(TileArea(first, last), piece.kind == RoutePieceKind::Track);
		}
		if (!stay_beside) continue;
		for (TileIndex tile : TileArea(first, last).Expand(2)) this->beside.insert(tile.base());
	}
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
	return GetRailBridgeType(length, this->wanted_speed);
}

std::span<const RouteSpan> GameRouteLand::GetBridges(uint32_t cell, DiagDirection dir)
{
	auto [it, is_new] = this->bridges.try_emplace(cell << 2 | to_underlying(dir));
	std::vector<RouteSpan> &result = it->second;
	TileIndex start{cell};
	if (!is_new || !this->IsFree(start)) return result;

	/* Only where normal track is no good. */
	int level = this->GetEdgeHeight(cell, ReverseDiagDir(dir));
	TileIndexDiff diff = TileOffsByDiagDir(dir);
	TileIndex next = start + diff;
	if (!IsInnerTile(next)) return result;
	bool lower = std::min(this->GetEdgeHeight(cell, dir), this->GetEdgeHeight(next.base(), dir)) < level;
	if (!lower && !IsTileType(next, TileType::Railway) && this->GetTrackPrice(next.base(), DiagDirToDiagTrack(dir)).has_value()) return result;

	uint max_length = _settings_game.construction.max_bridge_length;
	uint length = 0; // Without the ends.
	for (TileIndex end = next; length <= max_length && IsInnerTile(end) && result.size() < MAX_BRIDGE_ENDS; end += diff, length++) {
		/* The bridge is one level above its ends. */
		int height = this->GetEdgeHeight(end.base(), dir);
		if (height > level + 1) break;
		if (auto other = this->taken.find(end.base()); other != this->taken.end() && (!other->second || GetTileMaxZ(end) > level)) break;
		if (this->fresh.contains(end.base()) && GetTileMaxZ(end) > level) break;
		if (length == 0 || height != level || !this->IsFree(end)) continue;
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
	if (!this->IsFree(start)) return std::nullopt;
	Slope slope = GetTileSlope(start);
	if (slope != InclinedSlope(dir)) return std::nullopt;

	auto [it, is_new] = this->tunnels.try_emplace(cell << 2 | to_underlying(dir));
	if (!is_new) return it->second;

	CommandCost ret = Command<Commands::BuildTunnel>::Do({DoCommandFlag::Auto}, start, TransportType::Rail, this->railtype, INVALID_ROADTYPE);
	TileIndex end = _build_tunnel_endtile;
	/* The command would change the land at the other end if needed. */
	if (ret.Failed() || end == INVALID_TILE || !this->IsFree(end) || GetTileSlope(end) != ComplementSlope(slope)) return std::nullopt;
	if (std::ranges::any_of(this->taken_tunnels, [area = TileArea(start, end)](const TileArea &other) { return area.Intersects(other); })) return std::nullopt;
	it->second = RouteSpan{end.base(), ToPrice(ret.GetCost()), 100, RoutePieceKind::Tunnel};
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
	/* Another type could not be connected. */
	RailType wanted = this->weights.reuse > 0 ? this->GetExistingRailType() : INVALID_RAILTYPE;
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
		if (!better && rt != wanted) continue;
		best = rt;
		best_speed = speed;
		if (rt == wanted) break;
	}
	if (best == INVALID_RAILTYPE) return false;
	if (best != this->railtype) {
		this->railtype = best;
		this->land = std::make_unique<GameRouteLand>(best, best_speed);
		for (auto &list : this->platforms) list.clear();
		this->head_tracks = 0;
	}
	return true;
}

static constexpr int ROOM_DETOUR = 6; ///< How many tiles longer a line may be for space for one more platform.

/**
 * Get the free land beside platforms where more of them can be built.
 * @param platforms The platforms.
 * @param axis Their direction.
 * @param rows How many more there should be.
 * @return The tiles, only of complete platforms.
 */
std::vector<TileIndex> GetStationRoom(const TileArea &platforms, Axis axis, uint rows)
{
	std::vector<TileIndex> result;
	int length = axis == Axis::X ? platforms.w : platforms.h, width = axis == Axis::X ? platforms.h : platforms.w;
	for (int side : {-1, 1}) {
		for (int row = side < 0 ? -1 : width; rows > 0; row += side) {
			std::vector<TileIndex> tiles;
			for (int i = 0; i < length; i++) {
				TileIndex tile = axis == Axis::X ? TileAddWrap(platforms.tile, i, row) : TileAddWrap(platforms.tile, row, i);
				if (tile == INVALID_TILE || !IsInnerTile(tile) || !IsFreeTile(tile) || GetTileSlope(tile) != SLOPE_FLAT || GetTileZ(tile) != GetTileMaxZ(platforms.tile)) break;
				tiles.push_back(tile);
			}
			if (static_cast<int>(tiles.size()) != length) break;
			result.insert(result.end(), tiles.begin(), tiles.end());
			rows--;
		}
	}
	return result;
}

static std::set<TileIndex> ToSet(const std::vector<TileIndex> &tiles)
{
	return {tiles.begin(), tiles.end()};
}

/** Find good platforms near a place. */
void RoutePlanner::FindPlatforms(size_t index)
{
	const uint rows = this->GetRoomRows();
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
				score += static_cast<int64_t>(rows - GetStationRoom(area, axis, rows).size() / length) * ROOM_DETOUR;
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
 * @param layout The kind of line.
 */
void RoutePlanner::Start(TileIndex from, TileIndex to, RouteWeights weights, std::vector<uint32_t> pins, RouteLayout layout)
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
	this->Change(weights, std::move(pins), layout);
}

/**
 * Plan again between the same places.
 * @param weights What is important.
 * @param pins Tiles the line has to go through.
 * @param layout The kind of line.
 */
void RoutePlanner::Change(RouteWeights weights, std::vector<uint32_t> pins, RouteLayout layout)
{
	if (this->cargoes.None()) return;
	this->weights = weights;
	this->pins = std::move(pins);
	if (layout.options.HasChosenEnd()) layout.tracks = RouteTracks::Two; // They have a way in and a way out.
	this->layout = this->wanted = layout;
	if (layout.tracks == RouteTracks::Automatic) this->layout.tracks = RouteTracks::Passing;
	this->one_track.reset();
	this->one_track_trains.reset();
	this->can_reuse = false;
	this->search.reset();
	this->plan.reset();
	this->problem = STR_NULL;

	AutoRestoreBackup cur_company(_current_company, _local_company);
	if (!this->ChooseRailType()) {
		this->problem = STR_ROUTE_PLANNER_NO_TRAIN;
		return;
	}
	this->no_reuse = weights.reuse == 0;
	this->own_busy = false;
	this->bad_extensions.clear();
	this->single_line.reset();
	this->passing_unrated.clear();
	this->passing_choices.clear();
	for (auto &stops : this->platforms) stops.clear(); // These depend on the space beside them.
	this->Begin();
}

/** Begin with the first search. */
void RoutePlanner::Begin()
{
	this->land->ClearTaken();
	this->land->ClearBanned();
	this->land->SetCrossings(this->layout.options.crossings);
	this->crossings = 0;
	this->blocked = INVALID_TILE;
	this->land->SetForbidden({});
	for (auto &way : this->wrong_way) way.clear();
	this->try_branch = this->try_heads = false;
	this->own = this->no_reuse ? nullptr : std::make_unique<OwnTrack>(this->railtype);
	this->head_tracks = 0;
	if (this->layout.tracks == RouteTracks::Two) {
		this->land->SetReuse(this->own.get(), TrackUse::OneWay, this->weights.reuse);
		/* First with the platforms that are there, or with more beside them, whatever is possible. */
		bool existing = this->own != nullptr && !(this->FindExisting(0, TrackUse::OneWay).empty() && this->FindExisting(1, TrackUse::OneWay).empty());
		this->try_branch = existing;
		if (this->own != nullptr && !existing && this->StartBranch()) {
			this->try_heads = true;
			return;
		}
		if (!this->StartHeads(this->GetFirstHeadTracks())) this->problem = this->layout.options.HasChosenEnd() ? STR_ROUTE_PLANNER_NO_CHOSEN_HEAD : STR_ROUTE_PLANNER_NO_HEAD;
		return;
	}
	this->StartSingle();
}

/** Begin with the search for a line with one track. */
void RoutePlanner::StartSingle()
{
	this->land->SetReuse(this->own.get(), TrackUse::Both, this->weights.reuse);
	this->stage = Stage::Single;
	for (size_t i : {0, 1}) {
		if (this->platforms[i].empty()) this->FindPlatforms(i);
	}
	this->ChooseStations(TrackUse::Both);
	for (size_t i : {0, 1}) {
		/* Where the player wants more platforms at a station, a new one is only used when that is not possible. */
		if (this->layout.options.stations == RouteStations::Extend && !this->choices[i].empty()) continue;
		this->choices[i].insert(this->choices[i].end(), this->platforms[i].begin(), this->platforms[i].end());
		if (this->choices[i].empty()) {
			this->problem = STR_ROUTE_PLANNER_NO_PLATFORM;
			return;
		}
	}
	this->attempt = 0;
	this->StartSearch(this->weights);
}

/** Whether a station of the player serves a place. */
static bool IsNearPlace(const Station *st, IndustryID industry, TownID town)
{
	if (st->owner != _local_company || !st->facilities.Test(StationFacility::Train)) return false;
	if (industry != IndustryID::Invalid()) return Industry::Get(industry)->stations_near.contains(const_cast<Station *>(st));
	return town != TownID::Invalid() && st->town->index == town && Town::Get(town)->stations_near.contains(const_cast<Station *>(st));
}

/** Get the type of the track of the player at the places, to be able to connect to it. */
RailType RoutePlanner::GetExistingRailType() const
{
	for (size_t i : {1, 0}) {
		for (const Station *st : Station::Iterate()) {
			if (!IsNearPlace(st, this->places[i].industry, this->places[i].town)) continue;
			for (TileIndex tile : st->train_station) {
				if (st->TileBelongsToRailStation(tile)) return GetRailType(tile);
			}
		}
	}
	return INVALID_RAILTYPE;
}

/** A platform of a station that exists. */
struct PlatformRow {
	TileIndex tile; ///< Northern tile.
	Axis axis; ///< Direction.
	uint8_t length; ///< Number of tiles.
};

/** Get all platforms of a station that are long enough. */
static std::vector<PlatformRow> GetPlatformRows(const Station *st)
{
	std::vector<PlatformRow> rows;
	for (TileIndex tile : st->train_station) {
		if (!st->TileBelongsToRailStation(tile) || IsStationTileBlocked(tile)) continue;
		Axis axis = GetRailStationAxis(tile);
		TileIndexDiff diff = TileOffsByAxis(axis);
		auto is_same = [&](TileIndex other) { return st->TileBelongsToRailStation(other) && IsCompatibleTrainStationTile(other, tile); };
		if (is_same(tile - diff)) continue;
		uint length = 1;
		while (is_same(tile + diff * length)) length++;
		if (length >= RoutePlanner::MIN_LENGTH) rows.push_back({tile, axis, static_cast<uint8_t>(std::min(length, 99U))});
	}
	return rows;
}

/**
 * Get the stations of the player at a place that a new line can use.
 * @param index Which place.
 * @param use What kind of track they are connected to.
 */
std::vector<PlannedStop> RoutePlanner::FindExisting(size_t index, TrackUse use) const
{
	std::vector<PlannedStop> result;
	const Place &place = this->places[index];
	if (this->own == nullptr || this->layout.options.stations == RouteStations::New || this->layout.options.ends[index].IsChosen()) return result;
	/* When there is no room for more platforms, those that are there are better than another station. */
	if (this->layout.options.stations == RouteStations::Extend && !this->FindExtensions(index, use).empty()) return result;
	for (const Station *st : Station::Iterate()) {
		if (!IsNearPlace(st, place.industry, place.town)) continue;
		if (index == 1 && (GetAcceptanceMask(st) & this->cargoes).None()) continue;
		std::vector<PlatformRow> rows = GetPlatformRows(st);
		std::erase_if(rows, [&](const PlatformRow &row) { return this->own->GetUse(row.tile) != use || GetRailType(row.tile) != this->railtype; });
		/* Trains that wait for cargo must leave a platform for the others. */
		StationTrains trains = CountStationTrains(st->index);
		uint needed = trains.waiting + 1;
		/* The new train waits as well, and may never leave when it keeps those out that bring what its cargo is made of. */
		if (index == 0 && place.industry != IndustryID::Invalid() && trains.passing > 0) needed++;
		if (rows.size() < needed) continue;
		PlannedStop stop;
		stop.kind = PlannedStop::Kind::Existing;
		stop.station = st->index;
		stop.tile = rows.front().tile;
		stop.axis = rows.front().axis;
		stop.length = std::ranges::min(rows, {}, &PlatformRow::length).length;
		stop.tracks = static_cast<uint8_t>(std::min<size_t>(rows.size(), 99));
		stop.industry = place.industry;
		stop.town = place.town;
		result.push_back(stop);
	}
	return result;
}

/**
 * Get where the stations of the player at a place can get another platform, directly beside the others.
 * @param index Which place.
 * @param use What kind of track they are connected to.
 */
std::vector<PlannedStop> RoutePlanner::FindExtensions(size_t index, TrackUse use) const
{
	std::vector<PlannedStop> result;
	const Place &place = this->places[index];
	if (this->own == nullptr || this->layout.options.stations == RouteStations::New || this->layout.options.ends[index].IsChosen()) return result;
	uint radius = _settings_game.station.modified_catchment ? CA_TRAIN : CA_UNMODIFIED;
	for (const Station *st : Station::Iterate()) {
		if (!IsNearPlace(st, place.industry, place.town)) continue;
		if (index == 1 && (GetAcceptanceMask(st) & this->cargoes).None()) continue;
		for (const PlatformRow &row : GetPlatformRows(st)) {
			if (this->own->GetUse(row.tile) != use || GetRailType(row.tile) != this->railtype) continue;
			for (int side : {-1, 1}) {
				PlannedStop stop;
				stop.kind = PlannedStop::Kind::LineEnd;
				stop.station = st->index;
				stop.tile = row.axis == Axis::X ? TileAddWrap(row.tile, 0, side) : TileAddWrap(row.tile, side, 0);
				stop.axis = row.axis;
				stop.length = row.length;
				stop.industry = place.industry;
				stop.town = place.town;
				if (stop.tile == INVALID_TILE || this->bad_extensions.contains(stop.tile)) continue;
				TileArea area = GetPlatformArea(stop);
				bool fits = true, near = place.industry == IndustryID::Invalid();
				for (TileIndex t : area) fits &= IsInnerTile(t) && IsFreeTile(t) && GetTileMaxZ(t) == GetTileMaxZ(row.tile);
				for (TileIndex t : TileArea(area).Expand(radius)) near |= IsTileType(t, TileType::Industry) && GetIndustryIndex(t) == place.industry;
				if (!fits || !near) continue;
				CommandCost cost = CheckPlannedStop(stop, this->railtype);
				if (cost.Failed()) continue;
				stop.cost = cost.GetCost();
				result.push_back(stop);
			}
		}
	}
	return result;
}

/** Begin the lists of stations to choose from with those of the player. */
void RoutePlanner::ChooseStations(TrackUse use)
{
	for (size_t i : {0, 1}) this->choices[i] = this->FindExisting(i, use);
	/* On a single track, the new train needs a platform of its own at one end. */
	if (use == TrackUse::Both && !this->choices[1].empty()) this->choices[0].clear();
	for (size_t i : {0, 1}) {
		std::vector<PlannedStop> more = this->FindExtensions(i, use);
		for (const PlannedStop &stop : more) {
			if (use == TrackUse::OneWay) this->own->OpenStation(stop.station);
		}
		this->choices[i].insert(this->choices[i].end(), more.begin(), more.end());
	}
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
	for (size_t i : {0, 1}) this->SetEnds(i);
	this->SetRoom();
	weights.reuse = this->weights.reuse;
	this->search = std::make_unique<RouteSearch>(*this->land, weights, this->ends[0], this->ends[1], this->pins);
}

/** Get for how many more platforms there should be space. */
uint RoutePlanner::GetRoomRows() const
{
	static constexpr uint MAX_ROWS = 4;
	return (this->weights.room * MAX_ROWS + 50) / 100;
}

/** Keep the line away from the space beside the stations it can choose from, and beside those the player has. */
void RoutePlanner::SetRoom()
{
	std::unordered_set<uint32_t> room;
	if (uint rows = this->GetRoomRows(); rows > 0) {
		auto add = [&](const TileArea &area, Axis axis) {
			for (TileIndex tile : GetStationRoom(area, axis, rows)) room.insert(tile.base());
		};
		for (const auto &stops : this->choices) {
			for (const PlannedStop &stop : stops) {
				if (stop.kind != PlannedStop::Kind::Existing) add(GetPlatformArea(stop), stop.axis);
			}
		}
		for (const Station *st : Station::Iterate()) {
			if (st->owner != _local_company || !st->facilities.Test(StationFacility::Train)) continue;
			for (const PlatformRow &row : GetPlatformRows(st)) add(row.axis == Axis::X ? TileArea(row.tile, row.length, 1) : TileArea(row.tile, 1, row.length), row.axis);
		}
	}
	this->land->SetRoom(std::move(room));
}

/** Collect the ends of all stations the search can choose from. */
void RoutePlanner::SetEnds(size_t index)
{
	this->ends[index].clear();
	this->end_choices[index].clear();
	/* Rather a longer way than another station at the same place. */
	static constexpr uint32_t DETOUR = 80; ///< For each step of the preference, in hundredths of a tile.
	auto is_old = [](const PlannedStop &stop) { return stop.kind == PlannedStop::Kind::Existing || stop.IsExtension(); };
	bool has_station = std::ranges::any_of(this->choices[index], is_old);
	for (size_t i = 0; i < this->choices[index].size(); i++) {
		const PlannedStop &stop = this->choices[index][i];
		uint32_t missing = 0;
		if (uint rows = this->GetRoomRows(); rows > 0 && !is_old(stop)) {
			missing = rows - static_cast<uint>(GetStationRoom(GetPlatformArea(stop), stop.axis, rows).size() / stop.length);
		}
		for (RouteEnd end : this->GetEnds(stop, index == 1)) {
			end.dislike += missing * ROOM_DETOUR * 100;
			if (has_station && !is_old(stop)) end.dislike += this->weights.reuse * DETOUR;
			this->ends[index].push_back(end);
			this->end_choices[index].push_back(i);
		}
	}
}

/** Whether a line uses track or stations that are there already. */
static bool UsesOldTrack(const RoutePlan &plan)
{
	const TrainPlan &train = plan.trains.front();
	for (const PlannedStop *stop : {&train.from, &train.to}) {
		if (stop->kind == PlannedStop::Kind::Existing || stop->IsExtension()) return true;
	}
	return std::ranges::any_of(plan.track.pieces, [](const RoutePiece &piece) { return piece.reused && !IsFreeTile(TileIndex{piece.cell}); });
}

/**
 * Do some of the work.
 * @param time How long this may take.
 * @return Whether it is done.
 */
bool RoutePlanner::Step(std::chrono::microseconds time)
{
	if (this->search == nullptr && this->passing_unrated.empty()) return true;
	AutoRestoreBackup cur_company(_current_company, _local_company);
	if (!this->passing_unrated.empty()) {
		/* Each of them can take some time. */
		auto end = std::chrono::steady_clock::now() + time;
		do {
			this->RatePassing();
		} while (!this->passing_unrated.empty() && std::chrono::steady_clock::now() < end);
		if (!this->passing_unrated.empty()) return false;
		this->ChoosePassing();
		if (this->NextPassing()) return false;
	} else {
		if (!this->ContinueSearch(time)) return false;
		if (this->layout.tracks == RouteTracks::Passing && this->stage != Stage::Passing && this->StartPassing()) return false;
	}
	auto is_extended = [](const TrainPlan &plan) { return plan.from.IsExtension() || plan.to.IsExtension(); };
	if (this->layout.options.stations == RouteStations::Extend && this->weights.reuse > 0 && !(this->plan.has_value() && is_extended(this->plan->trains.front())) && this->GetExistingRailType() != INVALID_RAILTYPE) {
		/* There is no room for more platforms, or no way to them. Those that are there are better than another station. */
		this->layout.options.stations = RouteStations::Existing;
		this->Restart();
		if (this->search != nullptr) return false;
	}
	if (this->plan.has_value()) {
		this->plan->tracks = this->layout.tracks == RouteTracks::Two ? RouteTracks::Two : this->plan->passing > 0 ? RouteTracks::Passing : RouteTracks::One;
	}
	if (this->StartTwoTracks()) return false;
	this->ChooseTracks();
	return true;
}

/** Search again from the beginning, for #layout. */
void RoutePlanner::Restart()
{
	this->search.reset();
	this->plan.reset();
	this->trains.reset();
	this->problem = STR_NULL;
	this->no_reuse = this->weights.reuse == 0;
	this->own_busy = false;
	this->single_line.reset();
	this->passing_unrated.clear();
	this->passing_choices.clear();
	this->Begin();
}

/** When the player leaves the choice to us, and one track is not enough, look for a line with two. Returns whether there is something to search. */
bool RoutePlanner::StartTwoTracks()
{
	if (this->wanted.tracks != RouteTracks::Automatic || this->layout.tracks == RouteTracks::Two) return false;
	if (this->plan.has_value() && ((this->wanted.options.passing > 0 && this->plan->passing > 0) || !(this->NeedsMoreTracks() || (this->can_reuse && !UsesOldTrack(*this->plan))))) return false;
	this->one_track = std::move(this->plan);
	this->one_track_trains = std::move(this->trains);
	this->one_track_problem = this->problem;
	this->layout = this->wanted;
	this->layout.tracks = RouteTracks::Two;
	this->Restart();
	return this->search != nullptr;
}

/** Take the line with one track after all, if the one with two is not better. */
void RoutePlanner::ChooseTracks()
{
	if (this->wanted.tracks != RouteTracks::Automatic || this->layout.tracks != RouteTracks::Two) return;
	if (this->plan.has_value()) {
		if (!this->one_track.has_value() || this->IsBetterPassing(*this->one_track, *this->plan)) return;
		if (this->can_reuse && UsesOldTrack(*this->plan) && !UsesOldTrack(*this->one_track)) {
			/* The player may prefer the old track even if that is not the cheapest. */
			const TrainPlan &one = this->one_track->trains.front(), &two = this->plan->trains.front();
			const Money money = GetAvailableMoney(_local_company);
			bool enough = two.max_trains >= (this->wanted.trains > 0 ? std::min(this->wanted.trains, one.max_trains) : one.trains);
			if (enough && two.price <= one.price * (100 + this->weights.reuse) / 100 && (two.price <= money || one.price > money)) return;
		}
	}
	this->plan = std::move(this->one_track);
	this->trains = std::move(this->one_track_trains);
	this->problem = this->one_track_problem;
	this->one_track.reset();
}

/** Go on with the search. Returns whether everything is done. */
bool RoutePlanner::ContinueSearch(std::chrono::microseconds time)
{
	auto end = std::chrono::steady_clock::now() + time;
	RouteStatus status;
	do {
		status = this->search->Step(200);
	} while (status == RouteStatus::Searching && std::chrono::steady_clock::now() < end);

	if (status != RouteStatus::Searching && this->stage != Stage::Single) return this->NextStage(status);
	switch (status) {
		case RouteStatus::Searching: return false;
		case RouteStatus::Found: {
			std::optional<RoutePlan> other = std::move(this->plan);
			std::unique_ptr<TrainPlanner> other_trains = std::move(this->trains);
			this->plan.reset();
			if (this->attempt == 0) this->single_cost = this->search->GetResult().cost;
			this->Finish();
			if (other.has_value() && (!this->plan.has_value() || other->trains.front().price <= this->plan->trains.front().price)) {
				this->plan = std::move(other);
				this->trains = std::move(other_trains);
			}
			if (std::exchange(this->bypassed, false)) {
				/* Again without that platform. */
				this->search.reset();
				this->StartSingle();
				if (this->search != nullptr) return false;
				break;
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
	if (this->own == nullptr) return true;
	if (this->StartBranch()) return false;
	return this->StopReuse();
}

/** Get the number of platforms for the first try. */
uint8_t RoutePlanner::GetFirstHeadTracks() const
{
	uint8_t wanted = this->layout.options.platforms;
	return wanted == 0 ? 2 : Clamp<uint8_t>(wanted, 2, MAX_HEAD_TRACKS);
}

/** When it does not work with the track that is there, look for a line without it. Returns whether everything is done. */
bool RoutePlanner::StopReuse()
{
	this->search.reset();
	if (this->plan.has_value() || this->no_reuse) return true;
	if (std::exchange(this->try_branch, false) && this->StartBranch()) return false;
	if (std::exchange(this->try_heads, false)) {
		this->land->ClearTaken();
		if (this->StartHeads(this->GetFirstHeadTracks())) return false;
	}
	this->no_reuse = true;
	this->problem = STR_NULL;
	this->Begin();
	return this->search == nullptr;
}

/** Look for a line that is connected to one with two tracks. Returns whether that makes sense. */
bool RoutePlanner::StartBranch()
{
	if (!this->own->HasUse(TrackUse::OneWay)) return false;
	this->stage = Stage::BranchThere;
	this->land->ClearTaken();
	this->land->SetReuse(this->own.get(), TrackUse::OneWay, this->weights.reuse);
	this->ChooseStations(TrackUse::OneWay);
	const bool two = this->layout.tracks == RouteTracks::Two;
	if (two && this->choices[0].empty() && this->choices[1].empty()) return false;
	for (size_t i : {0, 1}) {
		if (two) {
			this->head_tracks = this->GetFirstHeadTracks();
			this->FindHeads(i);
			this->head_tracks = 0; // The list has to be made again for the normal search.
		}
		if (this->layout.options.stations == RouteStations::Extend && !this->choices[i].empty()) {
			this->SetEnds(i);
			continue;
		}
		const std::vector<PlannedStop> &others = two ? this->heads[i] : this->platforms[i];
		this->choices[i].insert(this->choices[i].end(), others.begin(), others.end());
		this->SetEnds(i);
		if (this->ends[i].empty()) return false;
	}
	this->land->SetForbidden(this->wrong_way[0]);
	this->search = std::make_unique<RouteSearch>(*this->land, this->weights, this->ends[0], this->ends[1], this->pins);
	return true;
}

/** Get how many pieces at the begin are away from other track. */
static size_t CountApart(std::span<const RoutePiece> pieces)
{
	return std::ranges::find_if(pieces, [](const RoutePiece &piece) { return piece.reused || piece.joins; }) - pieces.begin();
}

/** Get how many pieces at the end are away from other track. */
static size_t CountApartAtEnd(std::span<const RoutePiece> pieces)
{
	size_t n = 0;
	while (n < pieces.size() && !pieces[pieces.size() - 1 - n].reused && !pieces[pieces.size() - 1 - n].joins) n++;
	return n;
}

/** Look for the way back of a single track that is connected to a line with two. */
void RoutePlanner::StartBranchBack()
{
	const RouteResult &there = this->lines[0];
	this->stage = Stage::BranchBack;
	this->land->ClearTaken();
	std::span<const RoutePiece> pieces = there.pieces;
	size_t begin = 0, end = pieces.size();
	std::vector<RouteEnd> from, to;
	auto turn = [](RouteEnd e) {
		e.dir = ReverseDiagDir(e.dir);
		return e;
	};
	auto take_head = [this](const PlannedStop &stop) {
		for (const RailDesignTile &t : GetRailDesign(stop.design).tiles) this->land->Take(TileArea(TileAddXY(stop.design_tile, t.x, t.y), 1, 1), false);
	};
	if (this->stops[0].kind == PlannedStop::Kind::Existing || this->stops[0].kind == PlannedStop::Kind::Head) {
		to = this->GetEnds(this->stops[0], true);
		if (this->stops[0].kind == PlannedStop::Kind::Head) take_head(this->stops[0]);
	} else {
		begin = CountApart(pieces);
		to.push_back(turn(this->ends[0][there.from]));
		this->land->Take(GetPlatformArea(this->stops[0]), false);
	}
	if (this->stops[1].kind == PlannedStop::Kind::Existing || this->stops[1].kind == PlannedStop::Kind::Head) {
		from = this->GetEnds(this->stops[1], false);
		if (this->stops[1].kind == PlannedStop::Kind::Head) take_head(this->stops[1]);
	} else {
		end -= CountApartAtEnd(pieces);
		from.push_back(turn(this->ends[1][there.to]));
		this->land->Take(GetPlatformArea(this->stops[1]), false);
	}
	this->land->TakeLine(pieces.subspan(begin, end - begin), false);
	this->land->AllowBack(pieces.first(begin));
	this->land->AllowBack(pieces.subspan(end));
	this->land->SetForbidden(this->wrong_way[1]);
	this->search = std::make_unique<RouteSearch>(*this->land, this->weights, std::move(from), std::move(to));
}

/**
 * Find a depot that is there already, where trains come along on their way and can go on afterwards. When a new one could only
 * be joined straight on, this is better: trains leave such a depot in the direction they came from, and get lost.
 * @param ways The way there and maybe the way back.
 */
TileIndex RoutePlanner::FindPassedDepot(std::span<const RouteResult> ways) const
{
	/* On the way back first, then a new train goes to where it loads. */
	for (const RouteResult &way : std::views::reverse(ways)) {
		for (size_t i = 0; i < way.pieces.size(); i++) {
			const RoutePiece &piece = way.pieces[i];
			TileIndex tile{piece.cell};
			if (!piece.reused || piece.kind != RoutePieceKind::Track || !IsDiagonalTrackdir(piece.trackdir) || !IsPlainRailTile(tile)) continue;
			for (DiagDirDiff side : {DiagDirDiff::Right90, DiagDirDiff::Left90}) {
				DiagDirection dir = ChangeDiagDir(TrackdirToExitdir(piece.trackdir), side);
				TileIndex depot = tile - TileOffsByDiagDir(dir);
				if (!IsRailDepotTile(depot) || !IsTileOwner(depot, _local_company) || GetRailDepotDirection(depot) != dir || GetRailType(depot) != this->railtype) continue;
				if (!CanUseDepot(way.pieces, i, dir)) continue;
				if (GetTrackBits(tile).All(GetDepotTracks({depot, tile, dir, 0, false}))) return depot;
			}
		}
	}
	return INVALID_TILE;
}

/**
 * Whether trains on a line can go into a depot beside it and out again without a turn of 90 degrees.
 * @param pieces The line.
 * @param index The piece in front of the depot, a diagonal track.
 * @param dir The exit of the depot.
 */
bool CanUseDepot(std::span<const RoutePiece> pieces, size_t index, DiagDirection dir)
{
	DiagDirection along = TrackdirToExitdir(pieces[index].trackdir);
	for (Trackdir td : DiagdirReachesTrackdirs(dir)) {
		if (IsDiagonalTrackdir(td)) continue;
		bool ahead = TrackdirToExitdir(td) == along;
		if (ahead ? index + 1 >= pieces.size() : index == 0) continue;
		const RoutePiece &other = pieces[ahead ? index + 1 : index - 1];
		if (other.kind == RoutePieceKind::Track && TrackdirCrossesTrackdirs(td).Test(other.trackdir)) return false;
	}
	return true;
}

/**
 * Find room for a depot beside a track, as close to its beginning as possible.
 * @param all The track.
 * @param pieces The part of it where the depot can be.
 * @param used Tiles that are needed for something else.
 * @param only_exit Whether to look for one that trains can only leave, if the track is one-way.
 * @param one_way Whether trains only go in the direction of the track. Then the depot is placed close to its end.
 * @return The depot; without a tile if there is no room.
 */
PlannedDepot RoutePlanner::FindDepot(std::span<const RoutePiece> all, std::span<const RoutePiece> pieces, const std::set<TileIndex> &used, bool one_way, bool only_exit, bool straight) const
{
	auto try_depot = [&](TileIndex tile, DiagDirection dir, bool straight) -> std::optional<PlannedDepot> {
		PlannedDepot depot{tile - TileOffsByDiagDir(dir), tile, dir, 0, straight};
		if (!IsFreeTile(depot.tile) || used.contains(depot.tile)) return std::nullopt;
		CommandCost cost = CheckPlannedDepot(depot, this->railtype);
		if (cost.Failed()) return std::nullopt;
		depot.cost = cost.GetCost();
		return depot;
	};

	for (size_t n = 0; n < pieces.size() && !only_exit; n++) {
		size_t i = one_way ? pieces.size() - 1 - n : n;
		const RoutePiece &piece = pieces[i];
		TileIndex tile{piece.cell};
		if (piece.kind != RoutePieceKind::Track || !IsDiagonalTrackdir(piece.trackdir) || !IsFreeTile(tile) || GetTileSlope(tile) != SLOPE_FLAT) continue;
		size_t index = &piece - all.data();
		DiagDirection along = TrackdirToExitdir(piece.trackdir);
		for (DiagDirDiff side : {DiagDirDiff::Right90, DiagDirDiff::Left90}) {
			if (!CanUseDepot(all, index, ChangeDiagDir(along, side))) continue;
			if (auto depot = try_depot(tile, ChangeDiagDir(along, side), false); depot.has_value()) return *depot;
		}
	}

	/* Trains could never go back to a depot like the next ones, so that is only for when there is nothing else. */
	if (!straight || (one_way && !only_exit)) return {};

	/* A line that is diagonal all the way: join it straight on, in one of the directions. The train turns around at the
	 * platform. It leaves the tile along its axis, so the next piece is never at 90 degrees. */
	for (const RoutePiece &piece : pieces) {
		TileIndex tile{piece.cell};
		if (piece.kind != RoutePieceKind::Track || IsDiagonalTrackdir(piece.trackdir) || !IsFreeTile(tile) || GetTileSlope(tile) != SLOPE_FLAT) continue;
		for (Trackdir td : {ReverseTrackdir(piece.trackdir), piece.trackdir}) {
			if (one_way && td != piece.trackdir) continue;
			if (auto depot = try_depot(tile, TrackdirToExitdir(td), true); depot.has_value()) return *depot;
		}
	}
	return {};
}

/**
 * Add a track that was found to the plan.
 * @param[in,out] result The plan.
 * @param found The track.
 * @param there For the travel time in its direction, or \c nullptr.
 * @param back For the travel time in the other direction, or \c nullptr.
 */
void RoutePlanner::AddLine(RoutePlan &result, const RouteResult &found, std::vector<WayPiece> *there, std::vector<WayPiece> *back)
{
	const RailTypeInfo *rti = GetRailTypeInfo(this->railtype);
	auto add = [&](std::vector<WayPiece> &way, Trackdir td, int climb, uint speed, uint inside) {
		uint limit = rti->max_speed == 0 ? speed : speed == 0 ? rti->max_speed : std::min<uint>(rti->max_speed, speed);
		way.push_back({TrackdirToDirection(td), static_cast<int8_t>(climb), static_cast<uint16_t>(limit), rti->curve_speed, inside});
	};
	auto add_piece = [&](std::vector<WayPiece> &way, const RoutePiece &piece, Trackdir td, int climb) {
		if (piece.kind == RoutePieceKind::Track) {
			add(way, td, climb, 0, 0);
			return;
		}
		uint inside = DistanceManhattan(TileIndex{piece.cell}, TileIndex{piece.end}) - 1;
		uint speed = 0;
		if (piece.kind == RoutePieceKind::Bridge) speed = GetBridgeSpec(IsBridgeTile(TileIndex{piece.cell}) ? ::GetBridgeType(TileIndex{piece.cell}) : *this->land->GetBridgeType(inside))->speed;
		add(way, td, 0, speed, inside);
		add(way, td, 0, speed, 0);
	};
	for (const RoutePiece &piece : found.pieces) {
		uint length = DistanceManhattan(TileIndex{piece.cell}, TileIndex{piece.end});
		result.track.pieces.push_back(piece);
		result.track.bridges.push_back(piece.kind == RoutePieceKind::Bridge && !piece.reused ? *this->land->GetBridgeType(length - 1) : BridgeType{0});
		if (there != nullptr) add_piece(*there, piece, piece.trackdir, piece.climb);
		this->line.cost += piece.price;
		this->line.tiles.push_back(TileIndex{piece.cell});
		if (piece.end != piece.cell) this->line.tiles.push_back(TileIndex{piece.end});
	}
	if (back == nullptr) return;
	for (auto it = found.pieces.rbegin(); it != found.pieces.rend(); ++it) add_piece(*back, *it, ReverseTrackdir(it->trackdir), -it->climb);
}

/** Get a straight piece of flat track, for the travel time. */
static WayPiece MakeFlatPiece(RailType railtype, DiagDirection dir)
{
	const RailTypeInfo *rti = GetRailTypeInfo(railtype);
	return {TrackdirToDirection(DiagDirToDiagTrackdir(dir)), 0, rti->max_speed, rti->curve_speed, 0};
}

/**
 * Whether trains that use a station could not get to their depot from a new platform of the line. They use all platforms.
 * That platform is not used again.
 */
bool RoutePlanner::BypassesDepot(std::span<const RouteResult> ways)
{
	this->bypassed = false;
	if (this->own == nullptr) return false;
	for (const PlannedStop *stop : {&this->line.from, &this->line.to}) {
		if (!stop->IsExtension() || !this->own->NeedsDepotBefore(stop->station, this->GetSharedTiles(ways))) continue;
		this->bad_extensions.insert(stop->tile);
		this->bypassed = true;
	}
	return this->bypassed;
}

/** Get the length of a piece of track in 1/100 of a tile. */
static uint32_t GetPieceLength(const RoutePiece &piece)
{
	if (piece.kind == RoutePieceKind::Track) return IsDiagonalTrackdir(piece.trackdir) ? 100 : 50;
	return 100 * (DistanceManhattan(TileIndex{piece.cell}, TileIndex{piece.end}) + 1);
}

/** Whether another number of passing places is better. */
bool RoutePlanner::IsBetterPassing(const RoutePlan &before, const RoutePlan &now) const
{
	const TrainPlan &a = before.trains.front(), &b = now.trains.front();
	/* The player wants a certain number of them, and it is never more than that. */
	if (this->layout.options.passing > 0 && before.passing != now.passing) return now.passing > before.passing;
	if (this->layout.trains > 0) {
		uint8_t trains_a = std::min(this->layout.trains, a.max_trains), trains_b = std::min(this->layout.trains, b.max_trains);
		return trains_a != trains_b ? trains_b > trains_a : b.price < a.price;
	}
	const Money money = GetAvailableMoney(_local_company);
	if (b.price > money && a.price <= money) return false;
	return b.profit > a.profit;
}

/**
 * Get where the passing places of a line with one track should be.
 * @param number How many.
 * @param margin How far the first and the last one are from the stations, in percent of the line. For a single one only from the first station.
 * @return Their begin and end on the line in 1/100 of a tile. None if there is no room.
 */
std::vector<std::pair<uint32_t, uint32_t>> RoutePlanner::GetPassingZones(uint number, uint margin) const
{
	static constexpr uint32_t APART = 400; ///< For the switches.
	const SingleLine &single = *this->single_line;
	const uint32_t total = single.positions.back();
	const uint32_t length = (std::max(single.line.from.length, single.line.to.length) + 3) * 100;
	std::vector<std::pair<uint32_t, uint32_t>> result;
	uint32_t depot = UINT32_MAX;
	for (size_t i = 0; i < single.way.pieces.size(); i++) {
		if (single.way.pieces[i].cell == single.line.depot.track.base()) depot = single.positions[i];
	}
	uint32_t free = APART;
	for (uint i = 0; i < number; i++) {
		uint32_t middle = static_cast<uint32_t>(static_cast<uint64_t>(total) * (number == 1 ? margin : margin + (100 - 2 * margin) * i / (number - 1)) / 100);
		uint32_t begin = std::max(free, middle - std::min(middle, length / 2));
		if (begin + length + APART > total) begin = total - std::min(total, length + APART);
		/* Trains need the switches of the depot in both directions. */
		if (depot != UINT32_MAX && begin < depot + APART && depot < begin + length + APART) begin = depot + APART;
		if (begin < free || begin + length + APART > total) return {};
		result.emplace_back(begin, begin + length);
		free = begin + length + 2 * APART;
	}
	return result;
}

/** Tell the trains how far passing places are from each other. */
void RoutePlanner::SetPassingSections(const std::vector<std::pair<uint32_t, uint32_t>> &places)
{
	const uint32_t total = this->single_line->positions.back();
	uint32_t from = 0, longest = 0;
	for (const auto &[begin, end] : places) {
		longest = std::max(longest, begin - from);
		from = end;
	}
	this->line.passing = static_cast<uint>(places.size());
	this->line.section = CeilDiv(std::max(longest, total - from), 100);
	this->line.end_section = CeilDiv(std::max(places.front().first, total - from), 100);
}

/** Whether the line that was found is not enough for the trains that the player wants, or for those that would pay. */
bool RoutePlanner::NeedsMoreTracks()
{
	const TrainPlan now = this->plan->trains.front();
	if (this->wanted.trains > 0) return now.max_trains < this->wanted.trains;
	if (now.trains < now.max_trains) return false;

	/* As if the second track was free. */
	std::optional<RoutePlan> plan = this->plan;
	std::unique_ptr<TrainPlanner> trains = std::move(this->trains);
	PlannedLine line = this->line;
	this->line.passing = 0;
	this->line.single = false;
	this->line.gap = std::max<uint>(line.from.length, line.to.length);
	bool result = this->ChooseTrains() && this->plan->trains.front().trains > now.trains && this->plan->trains.front().profit > now.profit;
	this->plan = std::move(plan);
	this->trains = std::move(trains);
	this->line = std::move(line);
	this->problem = STR_NULL;
	return result;
}

/** Begin to look for passing places for the line with one track that was found. Returns whether there are any to rate. */
bool RoutePlanner::StartPassing()
{
	static constexpr uint MARGINS[] = {50, 33, 25, 20, 15, 10};
	this->passing_choices.clear();
	this->passing_unrated.clear();
	this->passing_rated.clear();
	if (!this->single_line.has_value() || !this->plan.has_value() || !this->plan->track.signals.empty()) return false;
	this->can_reuse = UsesOldTrack(*this->plan);
	const uint wanted = this->layout.options.passing;
	if (wanted == 0 && !this->NeedsMoreTracks()) return false;
	for (uint number = 1; number <= (wanted > 0 ? wanted : MAX_PASSING); number++) {
		for (uint margin : MARGINS) {
			if (margin <= 100 / (number + 1) && !this->GetPassingZones(number, margin).empty()) this->passing_unrated.emplace_back(number, margin);
		}
	}
	return !this->passing_unrated.empty();
}

/** Find out how good the next choice of passing places would be, if it is possible. */
void RoutePlanner::RatePassing()
{
	auto [number, margin] = this->passing_unrated.back();
	this->passing_unrated.pop_back();
	std::optional<RoutePlan> single = std::move(this->plan);
	std::unique_ptr<TrainPlanner> single_trains = std::move(this->trains);
	this->plan = this->single_line->plan;
	this->plan->passing = static_cast<uint8_t>(number);
	this->line = this->single_line->line;
	this->SetPassingSections(this->GetPassingZones(number, margin));
	/* Second track and signals. */
	this->line.cost += (RailBuildCost(this->railtype) * (this->line.from.length + 7) + _price[Price::BuildSignals] * 2) * static_cast<int64_t>(number);
	if (this->ChooseTrains() && this->IsBetterPassing(*single, *this->plan)) this->passing_rated.emplace_back(std::move(*this->plan), std::pair(number, margin));
	this->plan = std::move(single);
	this->trains = std::move(single_trains);
	this->line = this->single_line->line;
	this->problem = STR_NULL;
}

/** Choose the passing places that are worth a search. */
void RoutePlanner::ChoosePassing()
{
	static constexpr size_t MAX_CHOICES = 5; ///< How many to try.
	static constexpr size_t MAX_SAME = 2; ///< The same for each number of them, when the player wants as many as possible.
	std::ranges::stable_sort(this->passing_rated, [this](const auto &a, const auto &b) { return this->IsBetterPassing(b.first, a.first); });
	std::map<uint, size_t> same;
	for (const auto &[plan, choice] : this->passing_rated) {
		if (this->layout.options.passing > 0 ? same[choice.first]++ < MAX_SAME : this->passing_choices.size() < MAX_CHOICES) this->passing_choices.push_back(choice);
	}
	std::ranges::reverse(this->passing_choices);
	this->passing_rated.clear();
}

/** Begin the next search for passing places. Returns whether there is one. */
bool RoutePlanner::NextPassing()
{
	this->search.reset();
	if (this->layout.options.passing > 0 && this->plan.has_value()) {
		/* There is no need to look for fewer. */
		std::erase_if(this->passing_choices, [this](const auto &choice) { return choice.first <= this->plan->passing; });
	}
	if (this->passing_choices.empty()) return false;
	auto [number, margin] = this->passing_choices.back();
	this->passing_choices.pop_back();
	const SingleLine &single = *this->single_line;
	std::span<const RoutePiece> pieces = single.way.pieces;

	this->stage = Stage::Passing;
	this->land->ClearTaken();
	this->land->SetReuse(nullptr, TrackUse::Both, 0);
	for (const PlannedStop *stop : {&single.line.from, &single.line.to}) this->land->Take(GetPlatformArea(*stop), false);
	this->land->Take(TileArea(single.line.depot.tile, 1, 1), false);
	size_t next = 0;
	for (const auto &[begin, end] : this->GetPassingZones(number, margin)) {
		size_t first = next;
		while (first < pieces.size() && single.positions[first] < begin) first++;
		size_t last = first;
		while (last < pieces.size() && single.positions[last] < end) last++;
		this->land->AllowBack(pieces.subspan(next, first - next));
		this->land->TakeLine(pieces.subspan(first, last - first), true);
		next = last;
	}
	this->land->AllowBack(pieces.subspan(next));
	auto turn = [](RouteEnd e) {
		e.dir = ReverseDiagDir(e.dir);
		return e;
	};
	this->search = std::make_unique<RouteSearch>(*this->land, this->weights, std::vector<RouteEnd>{turn(single.to)}, std::vector<RouteEnd>{turn(single.from)});
	return true;
}

/** Add passing places to the line with one track, if they are good enough. */
void RoutePlanner::FinishPassing(const RouteResult &back)
{
	const SingleLine &single = *this->single_line;
	const std::vector<RoutePiece> &there = single.way.pieces;
	RoutePlan result = single.plan;
	std::optional<RoutePlan> other = std::move(this->plan);
	std::unique_ptr<TrainPlanner> other_trains = std::move(this->trains);
	PlannedLine other_line = std::move(this->line);
	auto give_up = [&]() {
		this->plan = std::move(other);
		this->trains = std::move(other_trains);
		this->line = std::move(other_line);
	};
	this->line = single.line;

	std::unordered_map<uint32_t, size_t> index;
	for (size_t i = 0; i < there.size(); i++) index[there[i].cell] = i;
	const uint32_t train = std::max(this->line.from.length, this->line.to.length) * 100 + 50;

	/* A train waits at the end of its track, before the switch, and all of it has to fit behind the other switch. */
	auto add_signal = [&](std::span<const RoutePiece> track) {
		uint32_t length = 0;
		std::optional<size_t> best;
		for (size_t i = 0; i < track.size(); i++) {
			length += GetPieceLength(track[i]);
			if (length >= train && track[i].kind == RoutePieceKind::Track && IsFreeTile(TileIndex{track[i].cell}) && TileIndex{track[i].cell} != single.line.depot.track) best = i;
		}
		if (!best.has_value()) return false;
		result.track.signals.push_back({track[*best].cell, track[*best].trackdir});
		return true;
	};
	std::vector<std::pair<uint32_t, uint32_t>> places;
	for (size_t i = 0; i < back.pieces.size(); i++) {
		if (back.pieces[i].reused) continue;
		size_t end = i;
		while (end < back.pieces.size() && !back.pieces[end].reused) end++;
		/* From one switch to the other. */
		const RoutePiece &leave = back.pieces[i], &enter = back.pieces[end - 1];
		auto last = index.find(leave.cell), first = index.find(enter.cell);
		if (!leave.joins || !enter.joins || end - i < 3 || last == index.end() || first == index.end() || first->second + 1 >= last->second) return give_up();
		if (leave.cell == single.line.depot.track.base() || enter.cell == single.line.depot.track.base()) return give_up();
		auto beside = std::span(back.pieces).subspan(i + 1, end - i - 2);
		if (std::ranges::any_of(beside, &RoutePiece::joins)) return give_up();
		if (!add_signal(std::span(there).subspan(first->second + 1, last->second - first->second - 1)) || !add_signal(beside)) return give_up();
		places.emplace_back(single.positions[first->second], single.positions[last->second + 1]);
		i = end - 1;
	}
	if (places.empty()) return give_up();
	std::ranges::sort(places);

	std::vector<WayPiece> way;
	way.push_back(MakeFlatPiece(this->railtype, ReverseDiagDir(single.to.dir)));
	this->AddLine(result, back, &way, nullptr);
	way.push_back(MakeFlatPiece(this->railtype, ReverseDiagDir(single.from.dir)));
	this->line.back = MakeRouteSteps(way);
	this->line.cost += _price[Price::BuildSignals] * static_cast<int64_t>(result.track.signals.size());
	this->SetPassingSections(places);
	result.passing = static_cast<uint8_t>(places.size());
	this->plan = std::move(result);
	if (!this->ChooseTrains() || (other.has_value() && !this->IsBetterPassing(*other, *this->plan))) give_up();
}

/** Add the train to the line that was found. */
void RoutePlanner::Finish()
{
	RouteResult found = this->search->GetResult();
	this->land->FindJoins(found);
	RoutePlan result;
	result.length = found.length;
	result.track.railtype = this->railtype;

	this->line = {};
	this->line.railtype = this->railtype;
	this->line.from = this->choices[0][this->end_choices[0][found.from]];
	this->line.to = this->choices[1][this->end_choices[1][found.to]];
	this->line.cargoes = this->cargoes;
	if (this->BypassesDepot({&found, 1})) return;

	/* Trains go over it in both directions. */
	std::vector<WayPiece> there, back;
	auto platform = [&](size_t i, size_t index) { return this->ends[i][index].dir; };
	there.push_back(MakeFlatPiece(this->railtype, platform(0, found.from)));
	back.push_back(MakeFlatPiece(this->railtype, ReverseDiagDir(platform(1, found.to))));
	this->AddLine(result, found, &there, &back);
	there.push_back(MakeFlatPiece(this->railtype, platform(1, found.to)));
	back.push_back(MakeFlatPiece(this->railtype, ReverseDiagDir(platform(0, found.from))));
	result.track.first = result.track.pieces.size();
	this->line.there = MakeRouteSteps(there);
	this->line.back = MakeRouteSteps(back);

	std::set<TileIndex> used;
	for (const RoutePiece &piece : found.pieces) {
		for (TileIndex tile : TileArea(TileIndex{piece.cell}, TileIndex{piece.end})) used.insert(tile);
	}
	for (const PlannedStop *stop : {&this->line.from, &this->line.to}) {
		for (TileIndex tile : GetPlatformArea(*stop)) used.insert(tile);
	}
	std::span<const RoutePiece> pieces = found.pieces;
	size_t apart = CountApart(pieces);
	bool shared = apart < pieces.size() || this->line.from.kind == PlannedStop::Kind::Existing || this->line.to.kind == PlannedStop::Kind::Existing;
	if (shared) {
		/* Where only the new train goes, and not next to other track. */
		if (this->line.from.kind == PlannedStop::Kind::Existing) {
			apart = CountApartAtEnd(pieces);
			pieces = pieces.last(apart);
			if (!pieces.empty()) pieces = pieces.subspan(1);
		} else {
			pieces = pieces.first(std::max<size_t>(apart, 1) - 1);
		}
	}
	/* Rather not where more platforms could be. */
	std::set<TileIndex> used_with_room = used;
	for (const PlannedStop *stop : {&this->line.from, &this->line.to}) {
		if (stop->kind != PlannedStop::Kind::Existing) used_with_room.merge(ToSet(GetStationRoom(GetPlatformArea(*stop), stop->axis, this->GetRoomRows())));
	}
	const RouteDepot wanted_depot = this->layout.options.depot;
	if (wanted_depot == RouteDepot::Existing && shared) this->line.depot.tile = this->FindPassedDepot({&found, 1});
	/* When more platforms are added later, trains come from all of them to a depot that is not too close to the station. */
	static constexpr size_t THROAT = 7;
	if (this->line.depot.tile == INVALID_TILE && pieces.size() > 2 * THROAT) this->line.depot = this->FindDepot(found.pieces, pieces.subspan(THROAT, pieces.size() - 2 * THROAT), used_with_room, false, false, false);
	for (bool straight : {false, true}) {
		if (straight && this->line.depot.tile == INVALID_TILE && pieces.size() > 2 * THROAT) this->line.depot = this->FindDepot(found.pieces, pieces.subspan(THROAT, pieces.size() - 2 * THROAT), used_with_room, false, false, true);
		for (const std::set<TileIndex> *tiles : {&used_with_room, &used}) {
			if (this->line.depot.tile == INVALID_TILE) this->line.depot = this->FindDepot(found.pieces, pieces, *tiles, false, false, straight);
		}
		if (this->line.depot.tile == INVALID_TILE && shared && wanted_depot != RouteDepot::New) this->line.depot.tile = this->FindPassedDepot({&found, 1});
	}
	if (this->line.depot.tile == INVALID_TILE && shared) {
		/* The other end, or else the depot of the other trains. */
		std::span<const RoutePiece> tail = std::span(found.pieces).last(CountApartAtEnd(found.pieces));
		if (tail.size() > 1) this->line.depot = this->FindDepot(found.pieces, tail.subspan(1), used, false);
		if (this->line.depot.tile == INVALID_TILE && wanted_depot != RouteDepot::New) this->line.depot.tile = this->own->FindDepot(this->GetSharedTiles({&found, 1}));
	}
	if (this->line.depot.tile == INVALID_TILE) {
		this->problem = STR_ROUTE_PLANNER_NO_DEPOT;
		return;
	}
	if (shared) {
		this->FinishShared(result.track, found);
		if (result.track.signals.empty()) return;
	}
	this->plan = std::move(result);
	const RoutePlan before = *this->plan;
	if (!this->ChooseTrains()) {
		this->plan.reset();
	} else if (shared) {
		/* The trains there should not get much slower, unless the player prefers that to more track. */
		const uint max_busy = RoutePlan::BUSY + this->weights.reuse * 6 / 5;
		uint64_t busy = 0;
		std::set<TileIndex> tiles = this->GetSharedTiles({&found, 1});
		for (const TrackUser &user : this->users) busy += static_cast<uint64_t>(user.hold) * 100 / user.cycle;
		const TrainPlan &train = this->plan->trains.front();
		uint64_t cycle = 2 * static_cast<uint64_t>(train.ticks) + 1400;
		busy += std::min<uint64_t>(100, (cycle * tiles.size() / std::max<size_t>(1, used.size()) + 700) * 100 / cycle);
		this->plan->busy = ClampTo<uint>(busy);
		if (busy > max_busy) {
			this->own_busy = true;
			this->plan.reset();
		}
	} else if (this->layout.tracks == RouteTracks::Passing) {
		std::vector<uint32_t> positions{0};
		for (const RoutePiece &piece : found.pieces) positions.push_back(positions.back() + GetPieceLength(piece));
		SingleLine now{before, this->line, found, this->ends[0][found.from], this->ends[1][found.to], std::move(positions)};
		/* Like the other choice in #Step. */
		if (this->attempt == 0 || !this->single_line.has_value() || this->single_line->line.cost > now.line.cost) this->single_line = std::move(now);
	}
}

/** Get all tiles of the line that exist already. */
std::set<TileIndex> RoutePlanner::GetSharedTiles(std::span<const RouteResult> ways) const
{
	std::set<TileIndex> result;
	for (const RouteResult &way : ways) {
		for (const RoutePiece &piece : way.pieces) {
			if (!piece.reused && !piece.joins) continue;
			for (TileIndex tile : TileArea(TileIndex{piece.cell}, TileIndex{piece.end})) result.insert(tile);
		}
	}
	for (const PlannedStop *stop : {&this->line.from, &this->line.to}) {
		if (stop->kind != PlannedStop::Kind::Existing) continue;
		const Station *st = Station::Get(stop->station);
		for (TileIndex tile : st->train_station) {
			if (st->TileBelongsToRailStation(tile)) result.insert(tile);
		}
	}
	return result;
}

/**
 * Make sure that trains can share a track that is used in both directions. The new train has at least one end of
 * the line for itself. It waits there until everything up to the other end is free, like the trains that are there.
 * @param[in,out] track The line; signals are added to it. None if that is not possible.
 * @param found The way.
 */
void RoutePlanner::FinishShared(PlannedTrack &track, const RouteResult &found)
{
	const std::vector<RoutePiece> &pieces = found.pieces;
	auto can_place = [&](const RoutePiece &piece) {
		TileIndex tile{piece.cell};
		return piece.kind == RoutePieceKind::Track && !piece.reused && !piece.joins && IsFreeTile(tile) && tile != this->line.depot.track;
	};
	if (this->line.from.kind != PlannedStop::Kind::Existing) {
		for (size_t i = CountApart(pieces); i-- > 0;) {
			if (!can_place(pieces[i])) continue;
			track.signals.push_back({pieces[i].cell, pieces[i].trackdir, false});
			break;
		}
	}
	if (this->line.to.kind != PlannedStop::Kind::Existing) {
		for (size_t i = pieces.size() - CountApartAtEnd(pieces); i < pieces.size(); i++) {
			if (!can_place(pieces[i])) continue;
			track.signals.push_back({pieces[i].cell, ReverseTrackdir(pieces[i].trackdir), false});
			break;
		}
	}
	std::set<TileIndex> tiles = this->GetSharedTiles({&found, 1});
	track.old_signals = this->own->GetWrongSignals(tiles);
	track.shared = this->own->GetConnected(tiles);
	this->users = this->own->GetUsers(tiles);
	/* No use without a signal for the new train. */
	if (track.signals.empty()) return;
	auto [missing, complete] = this->own->GetMissingSignals(tiles);
	for (auto [tile, td] : missing) track.signals.push_back({tile.base(), td, false, true});
	if (!complete) {
		/* Somewhere trains wait in a station until all of their way is free. */
		static constexpr uint32_t STOP_TICKS = 700;
		for (TrackUser &user : this->users) user.hold = std::max(user.hold, user.cycle - std::min(user.cycle, STOP_TICKS));
	}
	this->line.cost += _price[Price::BuildSignals] * static_cast<int64_t>(track.signals.size());
	for (const TrackUser &user : this->users) this->line.wait += static_cast<uint32_t>(static_cast<uint64_t>(user.hold) * user.hold / user.cycle / 2);
}

/**
 * Choose the trains for the line. The number is that of the player, or else the most profitable one.
 * @return Whether there are any.
 */
bool RoutePlanner::ChooseTrains()
{
	uint last = (this->line.gap == 0 && this->line.passing == 0) || this->line.single ? 1 : UINT8_MAX, first = 1;
	if (last > 1 && this->layout.trains > 0) first = last = this->layout.trains;
	Money money = GetAvailableMoney(_local_company);

	std::unique_ptr<TrainPlanner> best;
	uint worse = 0;
	bool replace = false;
	for (uint n = first; n <= last && worse < 3; n++) {
		this->line.trains = static_cast<uint8_t>(n);
		auto trains = std::make_unique<TrainPlanner>();
		if (!trains->PlanLine(this->line, this->GetStyle())) break;
		const TrainPlan &plan = trains->GetPlans().front();
		if (plan.max_trains == 0) break; // The others need all of it.
		if (this->layout.trains > 0 && n > plan.max_trains && best == nullptr) {
			/* Not so many. Then the trains are a bit different, so there may be room for even less. */
			best = std::move(trains);
			last = plan.max_trains;
			n = last - 1;
			replace = true;
			continue;
		}
		/* One is always shown, even when it is too expensive or makes a loss. */
		if (replace) {
			best = std::move(trains);
			break;
		}
		if (best != nullptr && (n > plan.max_trains || plan.price + plan.price / 20 > money)) break;
		if (best != nullptr && plan.profit <= best->GetPlans().front().profit) {
			worse++;
			continue;
		}
		worse = 0;
		best = std::move(trains);
	}
	if (best == nullptr) {
		this->problem = STR_ROUTE_PLANNER_NO_TRAIN;
		return false;
	}
	this->trains = std::move(best);
	this->plan->trains.assign(this->trains->GetPlans().begin(), this->trains->GetPlans().end());
	this->line.trains = this->plan->trains.front().trains;
	return true;
}

/** Where the tracks of a line are connected to a station, and the tiles it needs. */
struct HeadShape {
	RailDesign design; ///< The layout.
	TileIndexDiffC platform{}; ///< Northern tile of the platforms.
	RailDesignPort in{}; ///< Where trains arrive.
	RailDesignPort out{}; ///< Where they leave.
};

/** Get the shape of a station. */
static HeadShape GetHeadShape(const RailDesignSpec &spec)
{
	HeadShape shape{GetRailDesign(spec)};
	int x = INT_MAX, y = INT_MAX;
	for (const RailDesignTile &t : shape.design.tiles) {
		if (!t.platform) continue;
		x = std::min(x, t.x);
		y = std::min(y, t.y);
	}
	shape.platform = {static_cast<int16_t>(x), static_cast<int16_t>(y)};
	for (const RailDesignPort &port : shape.design.ports) (port.entrance ? shape.in : shape.out) = port;
	return shape;
}

/** Find room near a place for a station where two tracks end. */
void RoutePlanner::FindHeads(size_t index)
{
	const Place &place = this->places[index], &other = this->places[1 - index];
	uint radius = _settings_game.station.modified_catchment ? CA_TRAIN : CA_UNMODIFIED;
	auto middle = [](const TileArea &area) { return TileAddXY(area.tile, area.w / 2, area.h / 2); };
	TileIndex goal = middle(other.area);

	struct Found {
		int64_t score; ///< Lower is better.
		uint amount; ///< How much is produced or accepted there.
		PlannedStop stop; ///< The station.
	};
	std::vector<Found> found;
	/* Looking at each tile many times is slow. */
	std::unordered_map<uint32_t, bool> flat;
	auto is_flat = [&flat](TileIndex tile) {
		auto [it, is_new] = flat.try_emplace(tile.base());
		if (is_new) it->second = IsFreeTile(tile) && GetTileSlope(tile) == SLOPE_FLAT;
		return it->second;
	};
	const RouteEndStation &wanted = this->layout.options.ends[index];
	const uint8_t wanted_length = this->layout.options.length;
	for (uint8_t length = wanted_length > 0 ? wanted_length : LENGTH; length >= (wanted_length > 0 ? wanted_length : MIN_LENGTH) && found.empty(); length--) {
		for (uint8_t rotation = 0; rotation < 8; rotation++) {
			RailDesignSpec spec{wanted.IsChosen() ? wanted.type : RailDesignType::Terminus, wanted.platforms > 0 ? wanted.platforms : this->head_tracks, length, static_cast<uint8_t>(rotation % 4), rotation >= 4};
			HeadShape shape = GetHeadShape(spec);
			/* Trains keep to the right, so where they come and go at the same side it can't be mirrored. */
			const bool through = shape.in.side != shape.out.side;
			if (spec.flipped && !through) break;
			uint reach = radius + std::max(shape.design.width, shape.design.height);
			for (TileIndex tile : TileArea(place.area).Expand(reach)) {
				TileIndex last = TileAddWrap(tile, shape.design.width - 1, shape.design.height - 1);
				if (last == INVALID_TILE || !IsInnerTile(last)) continue;
				if (!std::ranges::all_of(shape.design.tiles, [&](const RailDesignTile &t) { return is_flat(TileAddXY(tile, t.x, t.y)); })) continue;

				PlannedStop stop;
				stop.kind = PlannedStop::Kind::Head;
				stop.design_tile = tile;
				stop.design = spec;
				stop.tile = TileAddXY(tile, shape.platform.x, shape.platform.y);
				stop.axis = rotation % 2 == 0 ? Axis::X : Axis::Y;
				stop.length = length;
				stop.tracks = spec.GetTracks();
				stop.industry = place.industry;
				stop.town = place.town;
				TileArea area = GetPlatformArea(stop);

				/* The place itself has to be reached, not another one next to it. */
				if (place.industry != IndustryID::Invalid()) {
					bool near = false;
					for (TileIndex t : TileArea(area).Expand(radius)) near |= IsTileType(t, TileType::Industry) && GetIndustryIndex(t) == place.industry;
					if (!near) continue;
				} else {
					int houses = 0;
					for (TileIndex t : TileArea(area).Expand(radius)) {
						if (IsTileType(t, TileType::House)) houses += GetTownIndex(t) == place.town ? 1 : -1;
					}
					if (houses <= 0) continue;
				}
				CommandCost cost = CheckPlannedStop(stop, this->railtype);
				if (cost.Failed()) continue;
				stop.cost = cost.GetCost();

				CargoArray amounts = index == 0 ? GetProductionAroundTiles(area.tile, area.w, area.h, radius) : GetAcceptanceAroundTiles(area.tile, area.w, area.h, radius).first;
				uint most = 0;
				for (CargoType cargo : this->cargoes) {
					if (amounts[cargo] >= (index == 0 ? 1U : 8U)) most = std::max(most, amounts[cargo]);
				}
				if (most == 0) continue;
				/* From where the line begins: a station that faces away needs a loop. */
				TileIndex port = TileAddXY(tile, shape.out.x, shape.out.y) + TileOffsByDiagDir(shape.out.side) * 4;
				if (!IsValidTile(port)) continue;
				int64_t score = DistanceManhattan(port, goal);
				if (through) {
					TileIndex entrance = TileAddXY(tile, shape.in.x, shape.in.y) + TileOffsByDiagDir(shape.in.side) * 4;
					if (!IsValidTile(entrance)) continue;
					score = (score + DistanceManhattan(entrance, goal)) / 2;
				}
				if (place.town != TownID::Invalid()) score -= std::min(most, 400U) / 4;
				uint rows = this->GetRoomRows();
				score += static_cast<int64_t>(rows - GetStationRoom(area, stop.axis, rows).size() / length) * ROOM_DETOUR;
				found.push_back({score, most, stop});
			}
		}
	}
	if (place.town != TownID::Invalid() && !found.empty()) {
		uint best = std::ranges::max(found, {}, &Found::amount).amount;
		std::erase_if(found, [best](const Found &f) { return f.amount * 2 < best; });
	}
	std::ranges::stable_sort(found, {}, &Found::score);

	std::vector<PlannedStop> &result = this->heads[index];
	result.clear();
	for (const auto &[score, amount, stop] : found) {
		if (result.size() >= MAX_PLATFORMS) break;
		if (std::ranges::any_of(result, [&stop](const PlannedStop &r) { return r.design.rotation == stop.design.rotation && r.design.flipped == stop.design.flipped && DistanceManhattan(r.tile, stop.tile) < 4; })) continue;
		result.push_back(stop);
	}
}

/**
 * Look whether there is room for a station.
 * @param index For which end of the line.
 * @param end The station.
 * @param length Length of the platforms, or 0 for what fits.
 * @return A place for it, if there is one.
 */
std::optional<PlannedStop> RoutePlanner::FindRoom(size_t index, const RouteEndStation &end, uint8_t length)
{
	if (this->cargoes.None() || this->railtype == INVALID_RAILTYPE) return std::nullopt;
	this->search.reset(); // This one is not for a line.
	AutoRestoreBackup cur_company(_current_company, _local_company);
	this->layout.options.ends[index] = end;
	this->layout.options.length = length;
	this->head_tracks = this->GetFirstHeadTracks();
	this->FindHeads(index);
	this->head_tracks = 0;
	if (this->heads[index].empty()) return std::nullopt;
	return this->heads[index].front();
}

/** Get a connection of a station for the search. */
static RouteEnd GetHeadEnd(const PlannedStop &stop, bool arrive)
{
	HeadShape shape = GetHeadShape(stop.design);
	const RailDesignPort &port = arrive ? shape.in : shape.out;
	return {TileAddXY(stop.design_tile, port.x, port.y).base(), arrive ? ReverseDiagDir(port.side) : port.side, ToPrice(stop.cost), 1};
}

/**
 * Get all possible connections of a station.
 * @param stop The station.
 * @param arrive For trains that arrive, or else for those that leave.
 */
std::vector<RouteEnd> RoutePlanner::GetEnds(const PlannedStop &stop, bool arrive) const
{
	if (stop.kind == PlannedStop::Kind::Head) return {GetHeadEnd(stop, arrive)};
	std::vector<RouteEnd> result;
	auto add = [&](TileIndex tile, Axis axis, uint8_t length, bool existing) {
		DiagDirection along = AxisToDiagDir(axis);
		TileIndex first = tile, last = tile + TileOffsByDiagDir(along) * (length - 1);
		for (DiagDirection dir : {along, ReverseDiagDir(along)}) {
			/* The line begins at the far end of the first platform, and arrives at the near end of the other. */
			TileIndex end = (dir == along) == arrive ? first : last;
			if (existing) {
				TileIndex outside = end + TileOffsByDiagDir(arrive ? ReverseDiagDir(dir) : dir);
				bool has_track = GetOwnTrackBits(outside).Any();
				/*
				 * Trains can only stop at a platform that nothing follows. With a connection at the other side they
				 * would need the track behind it as well, where a train waits for the platform.
				 */
				TileIndex behind = (end == first ? last : first) + TileOffsByDiagDir(arrive ? dir : ReverseDiagDir(dir));
				bool has_track_behind = GetOwnTrackBits(behind).Any();
				if (this->own->GetUse(tile) == TrackUse::OneWay ? !has_track : has_track_behind || (!has_track && !IsFreeTile(outside))) continue;
			}
			result.push_back({end.base(), dir, ToPrice(stop.cost), length});
		}
	};
	if (stop.kind != PlannedStop::Kind::Existing) {
		add(stop.tile, stop.axis, stop.length, false);
		if (!stop.IsExtension()) return result;
		/* Only where the tracks of the platforms beside it are. */
		TileIndexDiff side = TileOffsByAxis(OtherAxis(stop.axis));
		std::erase_if(result, [&](const RouteEnd &end) {
			TileIndex outside = TileIndex{end.cell} + TileOffsByDiagDir(arrive ? ReverseDiagDir(end.dir) : end.dir);
			return !IsFreeTile(outside) || (GetOwnTrackBits(outside - side).None() && GetOwnTrackBits(outside + side).None());
		});
	} else {
		for (const PlatformRow &row : GetPlatformRows(Station::Get(stop.station))) {
			if (this->own->GetUse(row.tile) != TrackUse::None && GetRailType(row.tile) == this->railtype) add(row.tile, row.axis, row.length, true);
		}
	}
	return result;
}

/**
 * Begin with the search for a line with two tracks.
 * @param tracks Number of platforms of the stations.
 * @return Whether there is room for the stations.
 */
bool RoutePlanner::StartHeads(uint8_t tracks)
{
	if (this->head_tracks != tracks) {
		this->head_tracks = tracks;
		std::vector<PlannedStop> existing[2] = {this->FindExisting(0, TrackUse::OneWay), this->FindExisting(1, TrackUse::OneWay)};
		for (size_t i : {0, 1}) {
			this->FindHeads(i);
			this->heads[i].insert(this->heads[i].begin(), existing[i].begin(), existing[i].end());
		}
	}
	if (this->heads[0].empty() || this->heads[1].empty()) {
		this->head_tracks = 0;
		return false;
	}
	this->tries = 0;
	this->StartTrack(Stage::Heads);
	return true;
}

/**
 * Look for a track of a line with two of them.
 * @param stage Which one.
 */
void RoutePlanner::StartTrack(Stage stage)
{
	this->stage = stage;
	this->land->ClearTaken();
	if (stage == Stage::Heads) {
		for (size_t i : {0, 1}) {
			this->choices[i] = this->heads[i];
			this->SetEnds(i);
		}
		this->SetRoom();
		this->search = std::make_unique<RouteSearch>(*this->land, this->weights, this->ends[0], this->ends[1], this->pins);
		return;
	}

	const size_t first = stage == Stage::There || stage == Stage::ThereLast ? 0 : 1; // Where the track begins.
	for (size_t i : {0, 1}) {
		const PlannedStop &stop = this->stops[i];
		if (stop.kind != PlannedStop::Kind::Head) continue;
		for (const RailDesignTile &t : GetRailDesign(stop.design).tiles) this->land->Take(TileArea(TileAddXY(stop.design_tile, t.x, t.y), 1, 1), false);
		/* Leave room for the other track. */
		RouteEnd other = GetHeadEnd(stop, i == first);
		DiagDirection away = i == first ? ReverseDiagDir(other.dir) : other.dir;
		TileIndex tile{other.cell};
		for (int n = 1; n <= 2; n++) {
			tile = AddTileIndexDiffCWrap(tile, TileIndexDiffCByDiagDir(away));
			if (tile == INVALID_TILE) break;
			this->land->Take(TileArea(tile, 1, 1), false);
		}
	}
	bool second = stage == Stage::Back || stage == Stage::ThereLast;
	if (second) this->land->TakeLine(this->lines[1 - first].pieces, true);
	this->land->SetForbidden(this->wrong_way[first]);
	this->search = std::make_unique<RouteSearch>(*this->land, this->weights, this->GetEnds(this->stops[first], false), this->GetEnds(this->stops[1 - first], true), first == 0 ? this->pins : std::vector<uint32_t>{});
}

/**
 * Go on after a search for a line with two tracks.
 * @param status How it ended.
 * @return Whether everything is done.
 */
bool RoutePlanner::NextStage(RouteStatus status)
{
	auto done = [this](StringID problem) {
		this->search.reset();
		/* With fewer platforms there was a line already. */
		this->problem = this->plan.has_value() ? STR_NULL : problem;
		return this->StopReuse();
	};
	auto try_others = [&]() {
		if (++this->tries >= MAX_TRIES) return done(STR_ROUTE_PLANNER_NO_WAY_TWO);
		for (size_t i : {0, 1}) {
			if (this->heads[i].size() > 1) this->heads[i].erase(this->heads[i].begin() + this->end_choices[i][i == 0 ? this->used_ends.first : this->used_ends.second]);
		}
		this->head_tracks = 0; // The list is not complete any more.
		this->StartTrack(Stage::Heads);
		return false;
	};

	bool found = status == RouteStatus::Found;
	if (this->stage == Stage::Passing) {
		if (found) {
			RouteResult back = this->search->GetResult();
			this->land->FindJoins(back);
			this->FinishPassing(back);
		}
		return !this->NextPassing();
	}
	RouteResult result = this->search->GetResult();
	this->land->FindJoins(result);
	switch (this->stage) {
		case Stage::BranchThere:
			if (!found) return this->StopReuse();
			this->stops[0] = this->choices[0][this->end_choices[0][result.from]];
			this->stops[1] = this->choices[1][this->end_choices[1][result.to]];
			/* Without a connection it is the same as before; and it needs some more track. */
			if (CountApart(result.pieces) == result.pieces.size() || (this->plan.has_value() && result.cost / 100 >= this->single_cost / 100 * (100 + this->weights.reuse) / 100)) return this->StopReuse();
			this->lines[0] = result;
			this->StartBranchBack();
			return false;

		case Stage::BranchBack: {
			if (!found) return this->StopReuse();
			this->lines[1] = result;
			std::optional<RoutePlan> other = std::move(this->plan);
			std::unique_ptr<TrainPlanner> other_trains = std::move(this->trains);
			this->plan.reset();
			this->FinishTwo();
			if (this->plan.has_value()) {
				this->problem = STR_NULL;
			} else if (other.has_value()) {
				this->plan = std::move(other);
				this->trains = std::move(other_trains);
				this->problem = STR_NULL;
			}
			if (std::exchange(this->bypassed, false) && this->StartBranch()) return false;
			if ((this->blocked != INVALID_TILE || std::exchange(this->turned_back, false)) && this->AvoidCrossing() && this->StartBranch()) return false;
			return this->StopReuse();
		}

		case Stage::Heads:
			if (!found) return done(status == RouteStatus::TooFar ? STR_ROUTE_PLANNER_TOO_FAR : STR_ROUTE_PLANNER_NO_WAY_TWO);
			this->used_ends = {result.from, result.to};
			this->stops[0] = this->choices[0][this->end_choices[0][result.from]];
			this->stops[1] = this->choices[1][this->end_choices[1][result.to]];
			this->StartTrack(Stage::There);
			return false;

		case Stage::There:
			if (!found) return try_others();
			this->lines[0] = result;
			this->StartTrack(Stage::Back);
			return false;

		case Stage::Back: case Stage::ThereLast:
			if (!found) {
				if (this->stage == Stage::ThereLast) return try_others();
				this->StartTrack(Stage::BackFirst);
				return false;
			}
			this->lines[this->stage == Stage::Back ? 1 : 0] = result;
			break;

		case Stage::BackFirst:
			if (!found) return try_others();
			this->lines[1] = result;
			this->StartTrack(Stage::ThereLast);
			return false;

		default: NOT_REACHED();
	}

	std::optional<RoutePlan> other = std::move(this->plan);
	std::unique_ptr<TrainPlanner> other_trains = std::move(this->trains);
	PlannedLine other_line = std::move(this->line);
	this->plan.reset();
	uint8_t tracks = this->head_tracks;
	this->FinishTwo();
	if (!this->plan.has_value() && (this->blocked != INVALID_TILE || std::exchange(this->turned_back, false)) && this->AvoidCrossing()) {
		this->plan = std::move(other);
		this->trains = std::move(other_trains);
		this->line = std::move(other_line);
		this->StartTrack(Stage::There);
		return false;
	}
	bool worse = false;
	if (other.has_value()) {
		/* More platforms have to be worth it. */
		const TrainPlan &before = other->trains.front();
		worse = !this->plan.has_value() || (this->layout.trains > 0 ? before.max_trains >= this->plan->trains.front().max_trains : before.profit >= this->plan->trains.front().profit);
		if (worse) {
			this->plan = std::move(other);
			this->trains = std::move(other_trains);
			this->line = std::move(other_line);
		}
	}
	if (!this->plan.has_value()) return done(this->problem);

	const TrainPlan &best = this->plan->trains.front();
	bool full = this->layout.trains > 0 ? this->layout.trains > best.max_trains : best.trains + 1 >= best.max_trains;
	bool can_grow = this->layout.options.platforms == 0 && std::ranges::any_of(this->layout.options.ends, [](const RouteEndStation &e) { return e.platforms == 0; });
	if (!worse && full && can_grow && tracks > 0 && tracks < MAX_HEAD_TRACKS && this->StartHeads(tracks + 1)) return false;
	return done(STR_NULL);
}

/**
 * Place signals along a one-way track, and remember the longest distance between them.
 * @param[in,out] track The line; the signals are added to it.
 * @param pieces The track. The stations have signals at both ends of it.
 * @param avoid Tiles that can't have a signal.
 */
void RoutePlanner::AddSignals(PlannedTrack &track, std::span<const RoutePiece> pieces, const std::set<uint32_t> &avoid)
{
	/* A whole train fits behind the first one, so it never stands on the crossover of a station. */
	const uint train = std::max(this->line.from.length, this->line.to.length) * 100;
	const uint wanted = this->layout.options.signals > 0 ? this->layout.options.signals * 100 : train;
	uint since = 0;
	bool first = true;
	auto measure = [&](uint more) {
		this->line.gap = std::max(this->line.gap, CeilDiv(since, 100) + more);
	};
	uint clear = train; // Distance since other track that has to stay free for others.
	for (size_t i = 0; i < pieces.size(); i++) {
		const RoutePiece &piece = pieces[i];
		uint length = piece.kind != RoutePieceKind::Track ? (DistanceManhattan(TileIndex{piece.cell}, TileIndex{piece.end}) + 1) * 100 : IsDiagonalTrackdir(piece.trackdir) ? 100 : 50;
		since += length;
		TileIndex tile{piece.cell};
		/* Behind the last shared tile a train is not in the way anymore, no matter how far the next signal is. */
		if (piece.joins || (piece.reused && !IsFreeTile(tile))) this->line.shared_gap = std::max(this->line.shared_gap, CeilDiv(since, 100));
		measure(0);
		if (piece.reused || piece.joins) {
			clear = 0;
			if (piece.reused && IsPlainRailTile(tile) && HasSignalOnTrackdir(tile, piece.trackdir)) since = 0;
			continue;
		}
		clear += length;
		if (piece.kind != RoutePieceKind::Track || !IsFreeTile(tile) || tile == this->line.depot.track || avoid.contains(piece.cell) || clear < train) continue;
		/* Trains wait before they come to other track, not on it. */
		bool before_other = i + 1 < pieces.size() && (pieces[i + 1].reused || pieces[i + 1].joins);
		if (since < (first ? std::max(wanted, train) : wanted) && !before_other) continue;
		first = false;
		track.signals.push_back({piece.cell, piece.trackdir});
		since = 0;
	}
	measure(1);
}

/**
 * Whether trains from all platforms of a station that exists can go along a new line.
 * @param stop The station where the line begins.
 * @param way The line.
 */
bool RoutePlanner::CanLeaveStation(const PlannedStop &stop, const RouteResult &way) const
{
	if (stop.kind != PlannedStop::Kind::Existing && !stop.IsExtension()) return true;
	auto begin = way.pieces.begin();
	if (stop.IsExtension()) {
		/* Other trains can come to the new platform, and the new ones to the others. */
		begin = std::ranges::find(way.pieces, true, &RoutePiece::reused);
		if (begin == way.pieces.end()) return false;
	}
	auto it = std::find_if(begin, way.pieces.end(), [](const RoutePiece &piece) { return !piece.reused; });
	if (it == way.pieces.begin()) return false;
	if (it == way.pieces.end()) return true;
	--it;
	return this->own->CanLeaveTo(stop.station, TileIndex{it->cell}, it->trackdir);
}

/**
 * Whether the line uses the track on which trains leave a station to get to it, or the other way around. Then trains that wait
 * for a platform would stand in the way of those that have to leave it first, and nothing moves anymore.
 * The next search keeps away from that track.
 */
bool RoutePlanner::FindTurnBack()
{
	this->turned_back = false;
	for (size_t i : {0, 1}) {
		for (bool away : {false, true}) {
			const PlannedStop &stop = away == (i == 0) ? this->line.from : this->line.to;
			if (stop.kind != PlannedStop::Kind::Existing && !stop.IsExtension()) continue;
			auto right = this->own->GetApproach(stop.station, away), wrong = this->own->GetApproach(stop.station, !away);
			std::erase_if(wrong, [&right](const auto &position) { return right.contains(position); });
			if (std::ranges::none_of(this->lines[i].pieces, [&wrong](const RoutePiece &piece) { return piece.reused && wrong.contains({TileIndex{piece.cell}, piece.trackdir}); })) continue;
			this->wrong_way[i].merge(wrong);
			this->turned_back = true;
		}
	}
	return this->turned_back;
}

/**
 * Whether trains would wait on a place where a one-way track crosses another one. When a train that arrives at a
 * station stands in the way of those that leave it, nothing moves anymore.
 * @return The place, or #INVALID_TILE.
 */
TileIndex RoutePlanner::FindBlockedCrossing(const RouteResult &way) const
{
	const std::vector<RoutePiece> &pieces = way.pieces;
	const uint length = std::max(this->line.from.length, this->line.to.length);
	for (size_t i = 0; i < pieces.size(); i++) {
		if (!pieces[i].joins || !IsTileType(TileIndex{pieces[i].cell}, TileType::Railway)) continue;
		/* Trains that go on along the other track wait for the same anyway. */
		if ((i > 0 && pieces[i - 1].reused) || (i + 1 < pieces.size() && pieces[i + 1].reused)) continue;
		if (this->own->IsWaitingPlace(TileIndex{pieces[i].cell}, length)) return TileIndex{pieces[i].cell};
		uint distance = 0;
		for (size_t j = i + 1; j < pieces.size() && distance < length; j++) {
			TileIndex tile{pieces[j].cell};
			if (pieces[j].reused && IsPlainRailTile(tile) && HasSignalOnTrackdir(tile, pieces[j].trackdir)) return TileIndex{pieces[i].cell};
			distance += DistanceManhattan(tile, TileIndex{pieces[j].end}) + 1;
		}
	}
	return INVALID_TILE;
}

/** Look for another way that does not cross other track where trains would wait. Returns whether that is worth a try. */
bool RoutePlanner::AvoidCrossing()
{
	static constexpr uint MAX_CROSSINGS = 8; ///< How often to try.
	/* Trains wait on the tiles next to it as well. */
	TileIndex blocked = std::exchange(this->blocked, INVALID_TILE);
	if (blocked != INVALID_TILE) {
		for (TileIndex tile : TileArea(blocked, 1, 1).Expand(2)) this->land->Ban(tile);
	}
	return ++this->crossings <= MAX_CROSSINGS;
}

/** Get the parts of a track that are away from other track, the last one first. */
static std::vector<std::span<const RoutePiece>> GetApart(std::span<const RoutePiece> pieces, const std::set<uint32_t> &joints)
{
	std::vector<std::span<const RoutePiece>> result;
	auto is_apart = [&](const RoutePiece &piece) { return !piece.reused && !piece.joins && !joints.contains(piece.cell); };
	for (size_t end = pieces.size(); end > 0;) {
		if (!is_apart(pieces[end - 1])) {
			end--;
			continue;
		}
		size_t begin = end;
		while (begin > 0 && is_apart(pieces[begin - 1])) begin--;
		/* The next piece may turn. */
		size_t first = begin == 0 ? 0 : begin + 1, last = end == pieces.size() ? end : end - 1;
		if (first < last) result.push_back(pieces.subspan(first, last - first));
		end = begin;
	}
	return result;
}

/** Put a line with two tracks together, and choose its trains. */
void RoutePlanner::FinishTwo()
{
	RoutePlan result;
	result.length = this->lines[0].length;
	result.track.railtype = this->railtype;

	this->line = {};
	this->line.railtype = this->railtype;
	this->line.from = this->stops[0];
	this->line.to = this->stops[1];
	this->line.single = this->stage == Stage::BranchBack && this->layout.tracks != RouteTracks::Two;
	this->line.cargoes = this->cargoes;

	std::vector<WayPiece> ways[2];
	for (size_t i : {0, 1}) {
		const PlannedStop &begin = i == 0 ? this->line.from : this->line.to, &end = i == 0 ? this->line.to : this->line.from;
		/* From the platform through the crossover, and the same at the other end. */
		auto count = [](const PlannedStop &stop, bool arrive) {
			if (stop.kind != PlannedStop::Kind::Head) return 1U;
			HeadShape shape = GetHeadShape(stop.design);
			return shape.design.GetPlatformDistance(arrive ? shape.in : shape.out);
		};
		auto side = [](std::span<const RoutePiece> pieces, bool last) {
			if (pieces.empty()) return DiagDirection::NE;
			return last ? TrackdirToExitdir(pieces.back().trackdir) : ReverseDiagDir(TrackdirToExitdir(ReverseTrackdir(pieces.front().trackdir)));
		};
		for (uint n = 0; n < count(begin, false); n++) ways[i].push_back(MakeFlatPiece(this->railtype, side(this->lines[i].pieces, false)));
		this->AddLine(result, this->lines[i], &ways[i], nullptr);
		if (i == 0) result.track.first = result.track.pieces.size();
		for (uint n = 0; n < count(end, true) + 1U; n++) ways[i].push_back(MakeFlatPiece(this->railtype, side(this->lines[i].pieces, true)));
	}
	this->line.there = MakeRouteSteps(ways[0]);
	this->line.back = MakeRouteSteps(ways[1]);

	std::set<TileIndex> used;
	for (const RoutePiece &piece : result.track.pieces) {
		for (TileIndex tile : TileArea(TileIndex{piece.cell}, TileIndex{piece.end})) used.insert(tile);
	}
	for (const PlannedStop *stop : {&this->line.from, &this->line.to}) {
		for (TileIndex tile : GetPlatformArea(*stop)) used.insert(tile);
		if (stop->kind != PlannedStop::Kind::Head) continue;
		for (const RailDesignTile &t : GetRailDesign(stop->design).tiles) used.insert(TileAddXY(stop->design_tile, t.x, t.y));
	}
	/* New trains go to load first. */
	if (this->BypassesDepot(this->lines)) return;
	if (this->own != nullptr) {
		for (const RouteResult &way : this->lines) {
			this->blocked = this->FindBlockedCrossing(way);
			if (this->blocked != INVALID_TILE) return;
		}
		if (this->FindTurnBack()) return;
	}
	if (this->own != nullptr && (!this->CanLeaveStation(this->line.from, this->lines[0]) || !this->CanLeaveStation(this->line.to, this->lines[1]))) {
		return;
	}
	std::set<uint32_t> joints, both;
	for (const RouteResult &way : this->lines) {
		for (const RoutePiece &piece : way.pieces) {
			if (piece.joins) joints.insert(piece.cell);
			/* New track that is used in both directions. */
			if (piece.reused && IsFreeTile(TileIndex{piece.cell})) both.insert(piece.cell);
		}
	}
	std::set<TileIndex> used_with_room = used;
	for (const PlannedStop *stop : {&this->line.from, &this->line.to}) {
		if (stop->kind != PlannedStop::Kind::Existing) used_with_room.merge(ToSet(GetStationRoom(GetPlatformArea(*stop), stop->axis, this->GetRoomRows())));
	}
	auto find_depot = [&](bool only_exit, bool keep_room, bool straight) {
		for (size_t i : {1, 0}) {
			for (std::span<const RoutePiece> part : GetApart(this->lines[i].pieces, joints)) {
				bool one_way = !both.contains(part.front().cell);
				if (this->line.depot.tile == INVALID_TILE) this->line.depot = this->FindDepot(this->lines[i].pieces, part, keep_room ? used_with_room : used, one_way, only_exit, straight);
			}
		}
	};
	const RouteDepot wanted_depot = this->layout.options.depot;
	if (wanted_depot == RouteDepot::Existing && this->own != nullptr) this->line.depot.tile = this->FindPassedDepot(this->lines);
	for (bool keep_room : {true, false}) find_depot(false, keep_room, false);
	if (this->line.depot.tile == INVALID_TILE && this->own != nullptr && wanted_depot != RouteDepot::New) this->line.depot.tile = this->FindPassedDepot(this->lines);
	for (bool only_exit : {false, true}) {
		for (bool keep_room : {true, false}) find_depot(only_exit, keep_room, true);
	}
	if (this->line.depot.tile == INVALID_TILE && this->own != nullptr && wanted_depot != RouteDepot::New) this->line.depot.tile = this->own->FindDepot(this->GetSharedTiles(this->lines));
	if (this->line.depot.tile == INVALID_TILE) {
		this->problem = STR_ROUTE_PLANNER_NO_DEPOT;
		return;
	}

	this->line.gap = 1;
	this->line.shared_gap = 0;
	this->line.shared_percent = 80 + this->weights.reuse / 2;
	joints.insert(both.begin(), both.end());
	for (const RouteResult &way : this->lines) this->AddSignals(result.track, way.pieces, joints);
	if (this->own != nullptr) {
		std::set<TileIndex> tiles = this->GetSharedTiles(this->lines);
		if (!tiles.empty()) {
			for (const TrackUser &user : this->own->GetUsers(tiles)) this->line.others.push_back(user.cycle);
			this->line.free_places = this->own->GetFreePlaces(tiles);
		}
	}
	this->line.cost += _price[Price::BuildSignals] * static_cast<int64_t>(result.track.signals.size());
	this->plan = std::move(result);
	if (!this->ChooseTrains()) this->plan.reset();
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
		if (piece.reused) {
			/* If it is not there yet, it is a new piece of the way there. */
			if (!IsFreeTile(tile) && !IsTileOwner(tile, _local_company) && !IsTileType(tile, TileType::Road)) return CMD_ERROR;
			continue;
		}
		switch (piece.kind) {
			case RoutePieceKind::Track:
				/* Something else was built here since. */
				if (!(piece.joins && IsPlainRailTile(tile) && IsTileOwner(tile, _local_company)) && !IsFreeTile(tile) && !IsTileType(tile, TileType::Road)) return CMD_ERROR;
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
	total.AddCost(_price[Price::BuildSignals] * static_cast<int64_t>(track.signals.size()));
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

/** Whether all signals of a new line are there. */
bool ArePlannedSignalsBuilt(const PlannedTrack &track)
{
	return std::ranges::all_of(track.signals, [](const RouteSignal &signal) {
		TileIndex tile{signal.cell};
		return IsPlainRailTile(tile) && HasSignalOnTrackdir(tile, signal.trackdir);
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
