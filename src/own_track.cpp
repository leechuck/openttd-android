/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

/** @file own_track.cpp What the track of the player looks like, to connect new lines to it. */

#include "stdafx.h"

#include <map>

#include "company_func.h"
#include "depot_base.h"
#include "map_func.h"
#include "own_track.h"
#include "rail_map.h"
#include "road_map.h"
#include "station_base.h"
#include "station_map.h"
#include "track_func.h"
#include "train.h"
#include "tunnelbridge_map.h"

#include "safeguards.h"

/** Get the track of the local company on a tile. */
TrackBits GetOwnTrackBits(TileIndex tile)
{
	if (!IsValidTile(tile)) return {};
	switch (GetTileType(tile)) {
		case TileType::Railway:
			if (!IsTileOwner(tile, _local_company)) return {};
			return IsPlainRail(tile) ? GetTrackBits(tile) : TrackBits{DiagDirToDiagTrack(GetRailDepotDirection(tile))};
		case TileType::Station: return HasStationRail(tile) && IsTileOwner(tile, _local_company) ? TrackBits{GetRailStationTrack(tile)} : TrackBits{};
		case TileType::Road: return IsLevelCrossing(tile) && IsTileOwner(tile, _local_company) ? TrackBits{GetCrossingRailTrack(tile)} : TrackBits{};
		case TileType::TunnelBridge:
			if (GetTunnelBridgeTransportType(tile) != TransportType::Rail || !IsTileOwner(tile, _local_company)) return {};
			return DiagDirToDiagTrack(GetTunnelBridgeDirection(tile));
		default: return {};
	}
}

/** Get where a train can go next. */
std::vector<OwnTrack::Position> OwnTrack::GetNext(Position from) const
{
	auto [tile, td] = from;
	DiagDirection dir = TrackdirToExitdir(td);
	if (IsTileType(tile, TileType::TunnelBridge) && GetTunnelBridgeDirection(tile) == dir) return {{GetOtherTunnelBridgeEnd(tile), td}};
	if (IsRailDepotTile(tile) && GetRailDepotDirection(tile) != dir) return {};

	TileIndex next = AddTileIndexDiffCWrap(tile, TileIndexDiffCByDiagDir(dir));
	if (next == INVALID_TILE) return {};
	TrackBits tracks = GetOwnTrackBits(next);
	if (tracks.None()) return {};
	if (IsTileType(next, TileType::TunnelBridge) && GetTunnelBridgeDirection(next) != dir) return {};
	if (IsRailDepotTile(next) && GetRailDepotDirection(next) != ReverseDiagDir(dir)) return {};

	TrackdirBits trackdirs = TrackdirReachesTrackdirs(td) & TrackBitsToTrackdirBits(tracks);
	trackdirs.Reset(TrackdirCrossesTrackdirs(td));
	std::vector<Position> result;
	for (Trackdir to : trackdirs) result.emplace_back(next, to);
	return result;
}

/** Add everything that is connected to a tile. */
void OwnTrack::Collect(TileIndex start)
{
	if (this->tiles.contains(start.base())) return;
	uint number = static_cast<uint>(this->networks.size());
	Network &network = this->networks.emplace_back();
	this->tiles[start.base()].network = number;
	network.tiles.push_back(start);
	bool one_way = false, unknown = false;
	for (size_t i = 0; i < network.tiles.size(); i++) {
		TileIndex tile = network.tiles[i];
		TrackBits tracks = GetOwnTrackBits(tile);
		for (Track track : tracks) {
			for (Trackdir td : {TrackToTrackdir(track), ReverseTrackdir(TrackToTrackdir(track))}) {
				for (const auto &[next, to] : this->GetNext({tile, td})) {
					if (this->tiles.try_emplace(next.base(), Tile{number, {}}).second) network.tiles.push_back(next);
				}
				if (!IsPlainRailTile(tile) || !HasSignalOnTrack(tile, track) || !HasSignalOnTrackdir(tile, td)) continue;
				network.signals.emplace_back(tile, td);
				SignalType type = GetSignalType(tile, track);
				if (type == SignalType::PathOneWay) {
					one_way = true;
					unknown |= HasSignalOnTrackdir(tile, ReverseTrackdir(td));
				} else {
					unknown |= type != SignalType::Path;
				}
			}
		}
	}
	network.use = unknown ? TrackUse::None : one_way ? TrackUse::OneWay : TrackUse::Both;
}

/**
 * Whether a train comes from a one-way signal to the back of another one, without a station in between. Then the track there
 * is used in both directions, as between passing places. More trains than planned could block each other.
 */
bool OwnTrack::LeadsToOtherDirection(Position signal) const
{
	if (GetSignalType(signal.first, TrackdirToTrack(signal.second)) != SignalType::PathOneWay) return false;
	std::vector<Position> todo{signal};
	std::set<Position> seen{signal};
	while (!todo.empty()) {
		Position cur = todo.back();
		todo.pop_back();
		for (const Position &next : this->GetNext(cur)) {
			if (IsRailDepotTile(next.first) || IsTileType(next.first, TileType::Station)) continue;
			if (IsPlainRailTile(next.first) && HasSignalOnTrack(next.first, TrackdirToTrack(next.second))) {
				if (HasSignalOnTrackdir(next.first, next.second)) continue;
				/* Others than one-way signals can be passed from behind. */
				if (GetSignalType(next.first, TrackdirToTrack(next.second)) == SignalType::PathOneWay) return true;
			}
			if (seen.insert(next).second) todo.push_back(next);
		}
	}
	return false;
}

/**
 * Whether no station has more than one platform on this track. With one-way signals this is a line with a single passing place.
 * Those with a track for each direction have at least two at one station.
 */
bool OwnTrack::HasSinglePlatforms(const Network &network) const
{
	std::map<std::pair<StationID, Axis>, std::set<uint>> rows;
	for (TileIndex tile : network.tiles) {
		if (!IsRailStationTile(tile)) continue;
		Axis axis = GetRailStationAxis(tile);
		rows[{GetStationIndex(tile), axis}].insert(axis == Axis::X ? TileY(tile) : TileX(tile));
	}
	return std::ranges::all_of(rows, [](const auto &station) { return station.second.size() == 1; });
}

/**
 * Follow the track from a one-way signal to the next ones, and note where trains go.
 * @param signal The signal.
 * @param forward Whether to go where the trains go, or where they come from.
 */
void OwnTrack::MarkDirections(Position signal, bool forward)
{
	std::vector<Position> todo{{signal.first, forward ? signal.second : ReverseTrackdir(signal.second)}};
	std::set<Position> seen(todo.begin(), todo.end());
	while (!todo.empty()) {
		Position cur = todo.back();
		todo.pop_back();
		Trackdir train = forward ? cur.second : ReverseTrackdir(cur.second);
		this->tiles[cur.first.base()].allowed.Set(train);
		for (const Position &next : this->GetNext(cur)) {
			if (IsRailDepotTile(next.first)) continue;
			Trackdir to = forward ? next.second : ReverseTrackdir(next.second);
			if (IsPlainRailTile(next.first) && HasSignalOnTrack(next.first, TrackdirToTrack(to)) && GetSignalType(next.first, TrackdirToTrack(to)) == SignalType::PathOneWay) continue;
			if (seen.insert(next).second) todo.push_back(next);
		}
	}
}

/** Get everything that is on the side of a signal where trains wait. */
std::set<TileIndex> OwnTrack::GetBehind(Position signal) const
{
	std::vector<Position> todo{{signal.first, ReverseTrackdir(signal.second)}};
	std::set<TileIndex> result{signal.first};
	std::set<Position> seen(todo.begin(), todo.end());
	while (!todo.empty()) {
		Position cur = todo.back();
		todo.pop_back();
		for (const Position &next : this->GetNext(cur)) {
			if (next.first == signal.first) continue;
			result.insert(next.first);
			/* Trains turn around in stations, and can come from any side at a junction. */
			for (Track track : GetOwnTrackBits(next.first)) {
				for (Trackdir td : {TrackToTrackdir(track), ReverseTrackdir(TrackToTrackdir(track))}) {
					if (td != ReverseTrackdir(next.second) && seen.emplace(next.first, td).second) todo.emplace_back(next.first, td);
				}
			}
		}
	}
	return result;
}

/** Get the stations a train goes to. */
static std::vector<StationID> GetTrainStations(const Train *v)
{
	std::vector<StationID> result;
	for (const Order &order : v->Orders()) {
		if (!order.IsType(OT_GOTO_STATION)) continue;
		StationID station = order.GetDestination().ToStationID();
		if (Station::IsValidID(station) && (result.empty() || result.back() != station)) result.push_back(station);
	}
	return result;
}

/** Get how many trains use some tiles: they are there, or go to a station there. */
uint OwnTrack::CountTrains(const std::set<TileIndex> &behind) const
{
	uint trains = 0;
	for (const Train *v : Train::Iterate()) {
		if (!v->IsFrontEngine() || v->owner != _local_company) continue;
		bool uses = behind.contains(v->tile);
		for (StationID id : GetTrainStations(v)) {
			const Station *st = Station::Get(id);
			uses |= std::ranges::any_of(behind, [st](TileIndex tile) { return st->TileBelongsToRailStation(tile); });
		}
		if (uses) trains++;
	}
	return trains;
}

/** Whether no train waits at a signal where another one has to pass. */
bool OwnTrack::IsSafe(const Network &network) const
{
	for (const Position &signal : network.signals) {
		std::set<TileIndex> behind = this->GetBehind(signal);
		if (this->CountTrains(behind) > 1) return false;
		if (std::ranges::any_of(network.signals, [&](const Position &other) { return other.first != signal.first && behind.contains(other.first); })) return false;
	}
	return true;
}

/**
 * Look at all track that is connected to stations of the local company.
 * @param railtype The type of track that is wanted.
 */
OwnTrack::OwnTrack(RailType railtype) : railtype(railtype)
{
	for (const Station *st : Station::Iterate()) {
		if (st->owner != _local_company || !st->facilities.Test(StationFacility::Train)) continue;
		for (TileIndex tile : st->train_station) {
			if (st->TileBelongsToRailStation(tile) && GetOwnTrackBits(tile).Any()) this->Collect(tile);
		}
	}
	for (Network &network : this->networks) {
		if (network.use == TrackUse::OneWay) {
			if (this->HasSinglePlatforms(network) || std::ranges::any_of(network.signals, [this](const Position &signal) { return this->LeadsToOtherDirection(signal); })) {
				network.use = TrackUse::None;
				continue;
			}
			for (const Position &signal : network.signals) {
				if (GetSignalType(signal.first, TrackdirToTrack(signal.second)) != SignalType::PathOneWay) continue;
				this->MarkDirections(signal, true);
				this->MarkDirections(signal, false);
			}
		} else if (network.use == TrackUse::Both && !this->IsSafe(network)) {
			network.use = TrackUse::None;
		}
	}
}

/** Get how the track on a tile is used. */
TrackUse OwnTrack::GetUse(TileIndex tile) const
{
	auto it = this->tiles.find(tile.base());
	return it == this->tiles.end() ? TrackUse::None : this->networks[it->second.network].use;
}

/** Whether there is any track with some use. */
bool OwnTrack::HasUse(TrackUse use) const
{
	return std::ranges::any_of(this->networks, [use](const Network &network) { return network.use == use; });
}

/** Whether new trains can go along a piece of track that exists. */
bool OwnTrack::CanFollow(TileIndex tile, Trackdir td) const
{
	auto it = this->tiles.find(tile.base());
	if (it == this->tiles.end() || IsRailDepotTile(tile) || !GetOwnTrackBits(tile).Test(TrackdirToTrack(td)) || GetTileRailType(tile) != this->railtype) return false;
	switch (this->networks[it->second.network].use) {
		case TrackUse::Both: return true;
		case TrackUse::OneWay:
			/* Behind a normal path signal waits a train that has the track for itself, unless it is that of a platform. */
			if (IsPlainRailTile(tile) && HasSignalOnTrack(tile, TrackdirToTrack(td)) && GetSignalType(tile, TrackdirToTrack(td)) != SignalType::PathOneWay) {
				Trackdir along = HasSignalOnTrackdir(tile, td) ? td : ReverseTrackdir(td);
				TileIndex behind = tile + TileOffsByDiagDir(TrackdirToExitdir(ReverseTrackdir(along)));
				if (!IsRailStationTile(behind) || !IsTileOwner(behind, _local_company)) return false;
			}
			return it->second.allowed.Test(td);
		default: return false;
	}
}

/** Whether new track can be connected to the track on a tile, or cross it. */
bool OwnTrack::CanConnect(TileIndex tile) const
{
	auto it = this->tiles.find(tile.base());
	if (it == this->tiles.end() || !IsPlainRailTile(tile) || HasSignals(tile) || GetRailType(tile) != this->railtype) return false;
	switch (this->networks[it->second.network].use) {
		case TrackUse::Both: return true;
		case TrackUse::OneWay:
			if (this->open.contains(tile.base())) return true;
			/* Not in front of a station, where the tracks of its platforms meet. */
			if (GetTrackBits(tile).Count() != 1) return false;
			for (Track track : GetTrackBits(tile)) {
				Trackdir td = TrackToTrackdir(track);
				if (it->second.allowed.Test(td) == it->second.allowed.Test(ReverseTrackdir(td))) return false;
			}
			return true;
		default: return false;
	}
}

/**
 * Allow connections where the tracks of the platforms of a station meet. That is for another platform of it: trains
 * reserve their way through there up to a platform, or away from it, and never stop on it.
 * @param station The station.
 */
void OwnTrack::OpenStation(StationID station)
{
	static constexpr uint DISTANCE = 6; ///< As far as the crossover goes.
	const Station *st = Station::Get(station);
	std::vector<std::pair<Position, uint>> todo;
	std::set<Position> seen;
	for (TileIndex tile : st->train_station) {
		if (!st->TileBelongsToRailStation(tile) || this->GetUse(tile) != TrackUse::OneWay) continue;
		Trackdir td = TrackToTrackdir(GetRailStationTrack(tile));
		for (Trackdir to : {td, ReverseTrackdir(td)}) todo.emplace_back(Position{tile, to}, 0);
	}
	while (!todo.empty()) {
		auto [cur, distance] = todo.back();
		todo.pop_back();
		for (const Position &next : this->GetNext(cur)) {
			if (!IsPlainRailTile(next.first) || distance >= DISTANCE || !seen.insert(next).second) continue;
			Track track = TrackdirToTrack(next.second);
			if (HasSignalOnTrack(next.first, track) && GetSignalType(next.first, track) == SignalType::PathOneWay) continue;
			this->open.insert(next.first.base());
			todo.emplace_back(next, distance + 1);
		}
	}
}

/**
 * Find a depot that is connected to some track.
 * @param tiles The track.
 * @return The depot, or #INVALID_TILE.
 */
TileIndex OwnTrack::FindDepot(const std::set<TileIndex> &tiles) const
{
	std::set<uint> numbers;
	for (TileIndex tile : tiles) {
		if (auto it = this->tiles.find(tile.base()); it != this->tiles.end()) numbers.insert(it->second.network);
	}
	for (uint number : numbers) {
		for (TileIndex tile : this->networks[number].tiles) {
			if (IsRailDepotTile(tile) && GetRailType(tile) == this->railtype) return tile;
		}
	}
	return INVALID_TILE;
}

/**
 * Whether trains go to a depot between a station and some other track. They can't do that from a new platform that is
 * connected only to the other track.
 * @param station The station.
 * @param way The other track.
 */
bool OwnTrack::NeedsDepotBefore(StationID station, const std::set<TileIndex> &way) const
{
	const Station *st = Station::Get(station);
	std::vector<Position> todo;
	std::set<Position> seen;
	for (TileIndex tile : st->train_station) {
		if (!st->TileBelongsToRailStation(tile) || !IsTileOwner(tile, _local_company)) continue;
		Trackdir td = TrackToTrackdir(GetRailStationTrack(tile));
		for (Trackdir to : {td, ReverseTrackdir(td)}) todo.emplace_back(tile, to);
	}
	std::set<TileIndex> depots;
	for (size_t i = 0; i < todo.size(); i++) {
		for (const Position &next : this->GetNext(todo[i])) {
			if (way.contains(next.first) || IsTileType(next.first, TileType::Station) || !seen.insert(next).second) continue;
			if (IsRailDepotTile(next.first)) {
				depots.insert(next.first);
			} else {
				todo.push_back(next);
			}
		}
	}
	if (depots.empty()) return false;
	for (const Train *t : Train::Iterate()) {
		if (t->owner != _local_company || !t->IsFrontEngine() || t->orders == nullptr) continue;
		bool from_here = false;
		/* Twice, as the first order comes after the last one. */
		for (int round = 0; round < 2; round++) {
			for (const Order &order : t->Orders()) {
				if (order.IsType(OT_GOTO_STATION)) from_here = order.GetDestination().ToStationID() == station;
				if (!from_here || !order.IsType(OT_GOTO_DEPOT) || order.GetDepotActionType().Test(OrderDepotActionFlag::NearestDepot)) continue;
				const Depot *depot = Depot::GetIfValid(order.GetDestination().ToDepotID());
				if (depot != nullptr && depots.contains(depot->xy)) return true;
			}
		}
	}
	return false;
}

/**
 * Whether trains from all platforms of a station come along a piece of one-way track.
 * @param station The station.
 * @param tile The tile.
 * @param td The direction there.
 */
bool OwnTrack::CanLeaveTo(StationID station, TileIndex tile, Trackdir td) const
{
	/* Go back from there. */
	std::vector<Position> todo{{tile, ReverseTrackdir(td)}};
	std::set<Position> seen(todo.begin(), todo.end());
	std::set<TileIndex> reached;
	while (!todo.empty()) {
		Position cur = todo.back();
		todo.pop_back();
		reached.insert(cur.first);
		for (const Position &next : this->GetNext(cur)) {
			auto it = this->tiles.find(next.first.base());
			if (IsRailDepotTile(next.first) || it == this->tiles.end() || !it->second.allowed.Test(ReverseTrackdir(next.second))) continue;
			if (seen.insert(next).second) todo.push_back(next);
		}
	}
	const Station *st = Station::Get(station);
	for (TileIndex t : st->train_station) {
		if (st->TileBelongsToRailStation(t) && this->GetUse(t) == TrackUse::OneWay && !reached.contains(t)) return false;
	}
	return true;
}

/**
 * Get the one-way track between a station and the stations around it.
 * @param station The station.
 * @param away Whether to get where trains go when they leave it, or else where they come from.
 * @return The tiles, with the direction of the trains.
 */
std::set<std::pair<TileIndex, Trackdir>> OwnTrack::GetApproach(StationID station, bool away) const
{
	const Station *st = Station::Get(station);
	std::vector<Position> todo;
	std::set<Position> result;
	for (TileIndex tile : st->train_station) {
		if (!st->TileBelongsToRailStation(tile) || this->GetUse(tile) != TrackUse::OneWay) continue;
		Trackdir td = TrackToTrackdir(GetRailStationTrack(tile));
		for (Trackdir to : {td, ReverseTrackdir(td)}) todo.emplace_back(tile, to);
	}
	while (!todo.empty()) {
		Position cur = todo.back();
		todo.pop_back();
		for (const Position &next : this->GetNext(cur)) {
			Trackdir train = away ? next.second : ReverseTrackdir(next.second);
			auto it = this->tiles.find(next.first.base());
			if (IsRailDepotTile(next.first) || IsRailStationTile(next.first) || it == this->tiles.end() || !it->second.allowed.Test(train)) continue;
			if (result.emplace(next.first, train).second) todo.push_back(next);
		}
	}
	return result;
}

/**
 * Whether trains that wait at a signal of one-way track can stand on a tile.
 * @param tile The tile.
 * @param length Length of the trains, in tiles.
 */
bool OwnTrack::IsWaitingPlace(TileIndex tile, uint length) const
{
	auto it = this->tiles.find(tile.base());
	if (it == this->tiles.end()) return false;
	std::vector<std::pair<Position, uint>> todo;
	std::set<Position> seen;
	for (Trackdir td : it->second.allowed) {
		if (GetOwnTrackBits(tile).Test(TrackdirToTrack(td))) todo.emplace_back(Position{tile, td}, 0);
	}
	while (!todo.empty()) {
		auto [cur, distance] = todo.back();
		todo.pop_back();
		if (IsPlainRailTile(cur.first) && HasSignalOnTrack(cur.first, TrackdirToTrack(cur.second)) && HasSignalOnTrackdir(cur.first, cur.second)) return true;
		if (distance >= length || IsRailStationTile(cur.first)) continue;
		for (const Position &next : this->GetNext(cur)) {
			auto other = this->tiles.find(next.first.base());
			if (IsRailDepotTile(next.first) || other == this->tiles.end() || !other->second.allowed.Test(next.second) || !seen.insert(next).second) continue;
			uint step = IsTileType(cur.first, TileType::TunnelBridge) ? std::max(1U, DistanceManhattan(cur.first, next.first)) : 1;
			todo.emplace_back(next, distance + step);
		}
	}
	return false;
}

/** Get the shortest way between two stations. */
std::set<TileIndex> OwnTrack::GetWay(StationID from, StationID to) const
{
	std::vector<Position> todo;
	std::map<Position, Position> parents;
	const Station *start = Station::Get(from), *end = Station::Get(to);
	auto allowed = [&](const Position &p) {
		auto it = this->tiles.find(p.first.base());
		if (it == this->tiles.end()) return false;
		return this->networks[it->second.network].use != TrackUse::OneWay || it->second.allowed.Test(p.second);
	};
	for (TileIndex tile : start->train_station) {
		if (!start->TileBelongsToRailStation(tile)) continue;
		for (Trackdir td : {TrackToTrackdir(GetRailStationTrack(tile)), ReverseTrackdir(TrackToTrackdir(GetRailStationTrack(tile)))}) {
			Position p{tile, td};
			if (!allowed(p)) continue;
			parents[p] = p;
			todo.push_back(p);
		}
	}
	for (size_t i = 0; i < todo.size(); i++) {
		Position cur = todo[i];
		if (end->TileBelongsToRailStation(cur.first)) {
			std::set<TileIndex> result{cur.first};
			while (parents[cur] != cur) {
				cur = parents[cur];
				result.insert(cur.first);
			}
			return result;
		}
		for (const Position &next : this->GetNext(cur)) {
			if (allowed(next) && parents.try_emplace(next, cur).second) todo.push_back(next);
		}
	}
	return {};
}

/**
 * Get how many more trains can go along some one-way track without filling the round trip of others. When there is a train in
 * front of every signal and at every platform of it, none of them can move anymore.
 * @param tiles The track.
 */
uint OwnTrack::GetFreePlaces(const std::set<TileIndex> &tiles) const
{
	uint result = UINT8_MAX;
	std::set<std::vector<StationID>> seen;
	for (const Train *v : Train::Iterate()) {
		if (!v->IsFrontEngine() || v->owner != _local_company || v->vehstatus.Test(VehState::Crashed)) continue;
		std::vector<StationID> stations = GetTrainStations(v);
		if (!seen.insert(stations).second) continue;
		std::set<TileIndex> round;
		for (size_t i = 0; i < stations.size(); i++) round.merge(this->GetWay(stations[i], stations[(i + 1) % stations.size()]));
		if (std::ranges::none_of(round, [&tiles](TileIndex tile) { return tiles.contains(tile); })) continue;

		/* The other signals are those of the platforms. */
		size_t places = std::ranges::count_if(round, [](TileIndex tile) {
			if (!IsPlainRailTile(tile)) return false;
			for (Track track : GetTrackBits(tile)) {
				if (HasSignalOnTrack(tile, track) && GetSignalType(tile, track) == SignalType::PathOneWay) return true;
			}
			return false;
		});
		for (StationID station : std::set<StationID>(stations.begin(), stations.end())) {
			const Station *st = Station::Get(station);
			std::set<std::pair<Axis, uint>> platforms;
			for (TileIndex tile : st->train_station) {
				if (!st->TileBelongsToRailStation(tile) || this->GetUse(tile) != TrackUse::OneWay) continue;
				Axis axis = GetRailStationAxis(tile);
				platforms.emplace(axis, axis == Axis::X ? TileY(tile) : TileX(tile));
			}
			/* A train that can't get away from the station keeps others from a platform. */
			places += std::max<size_t>(platforms.size(), 1) - 1;
		}
		/* With only a few free places, trains that leave a station soon stand in the way of those that arrive. */
		static constexpr size_t MAX_FULL_PERCENT = 75;
		places = places * MAX_FULL_PERCENT / 100;
		size_t trains = this->GetUsers(round).size();
		result = std::min(result, static_cast<uint>(places - std::min(places, trains)));
	}
	return result;
}

/**
 * Get the trains that use some tiles.
 * @param tiles The tiles.
 * @return About how long each of them needs.
 */
std::vector<TrackUser> OwnTrack::GetUsers(const std::set<TileIndex> &tiles) const
{
	std::vector<TrackUser> result;
	std::map<std::pair<StationID, StationID>, std::pair<uint, uint>> ways; // Number of tiles, and how many are of interest.
	for (const Train *v : Train::Iterate()) {
		if (!v->IsFrontEngine() || v->owner != _local_company || v->vehstatus.Test(VehState::Crashed)) continue;
		std::vector<StationID> stations = GetTrainStations(v);
		uint length = 0, shared = 0, stops = 0;
		for (size_t i = 0; i < stations.size(); i++) {
			auto [it, is_new] = ways.try_emplace({stations[i], stations[(i + 1) % stations.size()]});
			if (is_new) {
				std::set<TileIndex> way = this->GetWay(it->first.first, it->first.second);
				it->second.first = static_cast<uint>(way.size());
				it->second.second = static_cast<uint>(std::ranges::count_if(way, [&](TileIndex tile) { return tiles.contains(tile); }));
			}
			length += it->second.first;
			shared += it->second.second;
			const Station *st = Station::Get(stations[i]);
			stops += std::ranges::any_of(tiles, [st](TileIndex tile) { return st->TileBelongsToRailStation(tile); });
		}
		if (shared == 0) continue;
		static constexpr uint32_t STOP_TICKS = 700; ///< About how long loading or unloading takes.
		uint32_t tile_ticks = 2400 / std::max<uint>(20, v->vcache.cached_max_speed) + 1;
		uint32_t cycle = length * tile_ticks + static_cast<uint32_t>(stations.size()) * STOP_TICKS;
		result.push_back({std::max(1U, cycle), std::min(cycle, shared * tile_ticks + stops * STOP_TICKS)});
	}
	return result;
}

/**
 * Get the signals where a train would wait in the way of others, when a new line uses some tiles.
 * @param tiles The tiles that are used by the new line.
 */
std::vector<std::pair<TileIndex, Trackdir>> OwnTrack::GetWrongSignals(const std::set<TileIndex> &tiles) const
{
	std::vector<std::pair<TileIndex, Trackdir>> result;
	std::set<uint> touched;
	for (TileIndex tile : tiles) {
		if (auto it = this->tiles.find(tile.base()); it != this->tiles.end()) touched.insert(it->second.network);
	}
	for (uint number : touched) {
		if (this->networks[number].use != TrackUse::Both) continue;
		for (const Position &signal : this->networks[number].signals) {
			std::set<TileIndex> behind = this->GetBehind(signal);
			if (std::ranges::any_of(tiles, [&](TileIndex tile) { return behind.contains(tile); })) result.push_back(signal);
		}
	}
	return result;
}

/**
 * Get where signals are missing, so that the trains that are there wait outside of some tiles, and only block those
 * while they are on them.
 * @param tiles The tiles that are used by a new line.
 * @return The signals to build, and whether every train will have a place to wait.
 */
std::pair<std::vector<std::pair<TileIndex, Trackdir>>, bool> OwnTrack::GetMissingSignals(const std::set<TileIndex> &tiles) const
{
	static constexpr uint MAX_DISTANCE = 20; ///< How far away from the tiles a signal can be.
	std::set<Position> result, seen;
	bool complete = true;
	std::vector<Position> wrong = this->GetWrongSignals(tiles);
	auto is_wrong = [&](const Position &signal) { return std::ranges::find(wrong, signal) != wrong.end(); };

	std::vector<std::pair<Position, uint>> todo;
	auto add_next = [&](Position from, uint distance) {
		for (const Position &next : this->GetNext(from)) {
			if (!tiles.contains(next.first) && !IsRailDepotTile(next.first) && seen.insert(next).second) todo.emplace_back(next, distance);
		}
	};
	for (TileIndex tile : tiles) {
		if (this->GetUse(tile) != TrackUse::Both) continue;
		for (Track track : GetOwnTrackBits(tile)) {
			for (Trackdir td : {TrackToTrackdir(track), ReverseTrackdir(TrackToTrackdir(track))}) add_next({tile, td}, 0);
		}
	}
	while (!todo.empty()) {
		auto [cur, distance] = todo.back();
		todo.pop_back();
		TileIndex tile = cur.first;
		Position signal{tile, ReverseTrackdir(cur.second)};
		if (IsPlainRailTile(tile) && GetTrackBits(tile).Count() == 1) {
			if (HasSignals(tile)) {
				/* Trains wait here already. */
				if (HasSignalOnTrackdir(tile, signal.second) && !is_wrong(signal)) continue;
			} else {
				std::set<TileIndex> behind = this->GetBehind(signal);
				bool is_free = std::ranges::none_of(tiles, [&](TileIndex t) { return behind.contains(t); });
				const Network &network = this->networks[this->tiles.at(tile.base()).network];
				bool has_signal = std::ranges::any_of(network.signals, [&](const Position &other) { return behind.contains(other.first) && !is_wrong(other); });
				if (is_free && !has_signal && this->CountTrains(behind) <= 1) {
					result.insert(signal);
					continue;
				}
				if (!is_free || !has_signal) {
					complete = false;
					continue;
				}
			}
		}
		size_t before = todo.size();
		if (distance < MAX_DISTANCE && !IsTileType(tile, TileType::Station)) add_next(cur, distance + 1);
		if (todo.size() == before) complete = false;
	}
	return {{result.begin(), result.end()}, complete};
}

/** Get all track in both directions that is connected to some tiles. */
std::vector<TileIndex> OwnTrack::GetConnected(const std::set<TileIndex> &tiles) const
{
	std::set<uint> touched;
	for (TileIndex tile : tiles) {
		if (auto it = this->tiles.find(tile.base()); it != this->tiles.end()) touched.insert(it->second.network);
	}
	std::vector<TileIndex> result;
	for (uint number : touched) {
		const Network &network = this->networks[number];
		if (network.use == TrackUse::Both) result.insert(result.end(), network.tiles.begin(), network.tiles.end());
	}
	return result;
}
