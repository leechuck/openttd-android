/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

/** @file trouble.cpp Finds out what is wrong with trains and stations. */

#include "stdafx.h"

#include "trouble.h"

#include "cargotype.h"
#include "command_func.h"
#include "company_base.h"
#include "company_func.h"
#include "console_func.h"
#include "core/backup_type.hpp"
#include "depot_base.h"
#include "map_func.h"
#include "order_base.h"
#include "order_cmd.h"
#include "pbs.h"
#include "rail_map.h"
#include "settings_type.h"
#include "station_base.h"
#include "station_map.h"
#include "strings_func.h"
#include "timer/timer.h"
#include "timer/timer_game_tick.h"
#include "timer/timer_window.h"
#include "track_map.h"
#include "train.h"
#include "train_cmd.h"
#include "trouble_chain.h"
#include "tunnelbridge_map.h"
#include "vehicle_cmd.h"
#include "vehicle_func.h"
#include "waypoint_base.h"

#include "table/strings.h"

#include "safeguards.h"

static constexpr uint NOTE_DAYS = 2; ///< How often to look at the trains, in days.
static constexpr uint STANDING_DAYS = 3; ///< From then on a train stands still, instead of just stopping at a signal.
static constexpr uint TROUBLE_DAYS = 10; ///< From then on this is a problem.
static constexpr uint LOADING_DAYS = 30; ///< Waiting for a full load is a problem for others from then on.
static constexpr uint AIMLESS_DAYS = 60; ///< Even a slow train on a short way should have arrived by then.
static constexpr uint MIN_SAMPLES = 100; ///< Number of times to look at a train before judging what it does.
static constexpr uint NEAR = 3; ///< A train that turns back and forth within this distance does not get anywhere.
static constexpr uint SHORT_TRIP = 20; ///< Shorter trips do not pay.

/* ---- What trains have been doing ---- */

/** What was seen of a train. This is not part of the savegame. */
struct TrainNote {
	TileIndex anchor = INVALID_TILE; ///< Where it was when it last got anywhere.
	TimerGameTick::TickCounter since = 0; ///< When that was.
	TimerGameTick::TickCounter departure = 0; ///< When it was last seen at a stop, or got another order.
	VehicleOrderID order = INVALID_VEH_ORDER_ID; ///< The order it follows.
	TimerGameCalendar::Date age{}; ///< To notice when this is another train.
	uint samples = 0; ///< How often it was looked at.
	uint standing = 0; ///< How often it was at a station.
	uint waiting = 0; ///< How often it stood still elsewhere.
	uint travelling = 0; ///< How often it was on its way.
	uint load = 0; ///< Sum of the percentages of its load on its way.
	bool seen = false; ///< Whether it still exists.
};

static std::map<VehicleID, TrainNote> _notes; ///< What was seen of each train.
static std::vector<Trouble> _troubles; ///< What is wrong at the moment.

/** Get how much a train carries of what it can carry. */
static std::pair<uint, uint> GetLoad(const Train *v)
{
	uint amount = 0, capacity = 0;
	for (const Vehicle *u = v; u != nullptr; u = u->Next()) {
		amount += u->cargo.StoredCount();
		capacity += u->cargo_cap;
	}
	return {amount, capacity};
}

/** Look at all trains. This only reads the game, so it may happen in the middle of a tick. */
static const IntervalTimer<TimerGameTick> _note_timer({TimerGameTick::Priority::None, NOTE_DAYS * Ticks::DAY_TICKS}, [](auto) {
	if (_game_mode != GameMode::Normal) return;
	for (auto &[id, note] : _notes) note.seen = false;
	for (const Train *v : Train::Iterate()) {
		if (!v->IsFrontEngine()) continue;
		TrainNote &note = _notes[v->index];
		if (v->age < note.age) note = {};
		note.seen = true;
		note.age = v->age;
		TileIndex tile = v->GetMovingFront()->tile;
		if (note.anchor == INVALID_TILE || DistanceManhattan(tile, note.anchor) > NEAR) {
			note.anchor = tile;
			note.since = TimerGameTick::counter;
		}
		if (note.order != v->cur_real_order_index || !v->current_order.IsType(OT_GOTO_STATION) || v->vehstatus.Any({VehState::Stopped, VehState::Crashed})) {
			note.order = v->cur_real_order_index;
			note.departure = TimerGameTick::counter;
		}
		if (v->vehstatus.Any({VehState::Stopped, VehState::Crashed})) continue;
		note.samples++;
		if (v->current_order.IsType(OT_LOADING)) {
			note.standing++;
		} else if (v->cur_speed == 0) {
			note.waiting++;
		} else if (auto [amount, capacity] = GetLoad(v); capacity > 0) {
			note.travelling++;
			note.load += amount * 100 / capacity;
		}
	}
	std::erase_if(_notes, [](const auto &i) { return !i.second.seen; });
});

/** Forget everything, because there is another game. */
void ResetTroubles()
{
	_notes.clear();
	_troubles.clear();
}

/** Get for how many days a train has not got anywhere. */
static uint GetStandingDays(const Train *v)
{
	auto it = _notes.find(v->index);
	if (it == _notes.end() || it->second.anchor == INVALID_TILE) return 0;
	if (DistanceManhattan(v->GetMovingFront()->tile, it->second.anchor) > NEAR || TimerGameTick::counter < it->second.since) return 0;
	return static_cast<uint>((TimerGameTick::counter - it->second.since) / Ticks::DAY_TICKS);
}

/** Get for how many days a train has been on its way to the next stop. */
static uint GetTravelDays(const Train *v)
{
	auto it = _notes.find(v->index);
	if (it == _notes.end() || it->second.order != v->cur_real_order_index || TimerGameTick::counter < it->second.departure) return 0;
	return static_cast<uint>((TimerGameTick::counter - it->second.departure) / Ticks::DAY_TICKS);
}

/* ---- Looking along the track ---- */

/** Get where a train wants to go. */
static Goal GetGoal(const Train *v)
{
	auto get = [](const Order &order) -> Goal {
		switch (order.GetType()) {
			case OT_GOTO_STATION: case OT_GOTO_WAYPOINT: return {order.GetDestination().ToStationID(), INVALID_TILE};
			case OT_GOTO_DEPOT: {
				const Depot *depot = Depot::GetIfValid(order.GetDestination().ToDepotID());
				return {StationID::Invalid(), depot != nullptr ? depot->xy : INVALID_TILE};
			}
			default: return {};
		}
	};
	Goal goal = get(v->current_order);
	if (goal.IsValid() || v->orders == nullptr) return goal;
	/* It is about to leave. */
	VehicleOrderID n = v->GetNumOrders();
	for (VehicleOrderID i = 0; i < n; i++) {
		const Order *order = v->GetOrder((v->cur_real_order_index + i) % n);
		if (order != nullptr && !order->IsType(OT_IMPLICIT)) goal = get(*order);
		if (goal.IsValid()) break;
	}
	return goal;
}

/** Get the end of a train, seen from its front. */
static TrackNode GetFrontNode(const Train *v)
{
	const Train *front = v->GetMovingFront();
	return {front->tile, front->GetVehicleTrackdir()};
}

/** Get where a train would begin if it turned around. */
static TrackNode GetBackNode(const Train *v)
{
	const Train *back = v->GetMovingBack();
	/* Out of a depot there is only one way. */
	if (back->track == Track::Depot) return {back->tile, back->GetVehicleTrackdir()};
	return {back->tile, ReverseTrackdir(back->GetVehicleTrackdir())};
}

/** Find a train that keeps others from using a piece of track. */
static const Train *GetTrainOnTrack(TileIndex tile, Track track, const Train *except)
{
	if (IsRailDepotTile(tile)) return nullptr;
	const Train *found = nullptr;
	auto look = [&](TileIndex t) {
		for (const Vehicle *u : VehiclesOnTile(t)) {
			if (u->type != VehicleType::Train || u->First() == except) continue;
			const Train *part = Train::From(u);
			if (part->track != Track::Wormhole && !TracksOverlap(part->track | track)) continue;
			if (found == nullptr || u->First()->index < found->index) found = part->First();
		}
	};
	look(tile);
	if (found == nullptr && IsTileType(tile, TileType::TunnelBridge)) look(GetOtherTunnelBridgeEnd(tile));
	if (found != nullptr) return found;

	for (Track reserved : GetReservedTrackbits(tile)) {
		if (reserved != track && !TracksOverlap(TrackBits{reserved} | track)) continue;
		const Train *holder = GetTrainForReservation(tile, reserved);
		if (holder != nullptr && holder->First() != except) return holder->First();
	}
	return nullptr;
}

/** Whether a train that goes here may wait in front of the next piece of track. */
static bool HasSignalInFront(const TrackNode &node)
{
	return IsPlainRailTile(node.tile) && HasSignalOnTrackdir(node.tile, node.td);
}

/** What is in the way of a train. */
struct Obstacles {
	std::vector<VehicleID> trains; ///< These trains.
	std::vector<TileIndex> way; ///< The way to the first of them.
	bool free = false; ///< Whether there is a free way to a place to wait.
	bool platforms = false; ///< Whether all of them are at the next stop.
};

/** Find the trains within the same block as a signal, wherever they are. */
static void FindTrainsInBlock(const TrackNode &signal, const Train *v, std::vector<VehicleID> &trains)
{
	std::vector<TrackNode> todo{signal};
	std::set<uint64_t> seen{signal.Key()};
	auto add = [&](const TrackNode &node) {
		if (seen.size() < 2000 && seen.insert(node.Key()).second) todo.push_back(node);
	};
	while (!todo.empty()) {
		TrackNode node = todo.back();
		todo.pop_back();
		TrackStepResult step = FollowRails(node, v->owner, v->compatible_railtypes);
		if (step.tile == INVALID_TILE) continue;
		for (Trackdir td : step.trackdirs) {
			Track track = TrackdirToTrack(td);
			if (const Train *other = GetTrainOnTrack(step.tile, track, v); other != nullptr) {
				if (std::ranges::find(trains, other->index) == trains.end()) trains.push_back(other->index);
			}
			if (IsPlainRailTile(step.tile) && HasSignalOnTrack(step.tile, track)) continue;
			add({step.tile, td});
			/* Trains can also stand on a track that joins this one. */
			if (!IsRailDepotTile(step.tile)) add({step.tile, ReverseTrackdir(td)});
		}
	}
}

/**
 * Find what is in the way of a train.
 * @param v The train.
 * @param start Where it is.
 * @param map The track from there, with the way to the next stop.
 */
static Obstacles FindObstacles(const Train *v, const TrackMap &map)
{
	Obstacles result;
	std::vector<int32_t> todo{0};
	std::set<int32_t> seen{0};
	std::optional<TrackNode> block;
	size_t at_goal = 0;
	for (size_t n = 0; n < todo.size(); n++) {
		const TrackMap::Info &info = map.nodes[todo[n]];
		if (info.goal && todo[n] != 0) {
			result.free = true;
			continue;
		}
		for (int32_t i : info.next) {
			if (!map.IsUseful(i) || !seen.insert(i).second) continue;
			const TrackNode &node = map.nodes[i].node;
			Track track = TrackdirToTrack(node.td);

			const Train *other = nullptr;
			if (IsRailStationTile(node.tile) && DiagDirToAxis(TrackdirToExitdir(node.td)) == GetRailStationAxis(node.tile)) {
				/* The whole platform has to be free. */
				TileIndexDiff diff = TileOffsByDiagDir(TrackdirToExitdir(ReverseTrackdir(node.td)));
				for (TileIndex t = node.tile; other == nullptr && IsValidTile(t) && IsCompatibleTrainStationTile(t, node.tile) && t != info.node.tile; t += diff) other = GetTrainOnTrack(t, track, v);
			} else {
				other = GetTrainOnTrack(node.tile, track, v);
			}
			if (other != nullptr) {
				if (std::ranges::find(result.trains, other->index) == result.trains.end()) {
					if (result.trains.empty()) result.way = map.GetWay(i);
					result.trains.push_back(other->index);
					if (map.nodes[i].goal) at_goal++;
				}
				continue;
			}
			/* It stands in front of the first signal; if there is another one behind that, it can wait there. */
			bool signal = HasSignalInFront(node);
			if (signal && todo[n] == 0) {
				if (HasBlockSignalOnTrackdir(node.tile, node.td)) block = node;
			} else if (signal) {
				result.free = true;
				continue;
			}
			todo.push_back(i);
		}
	}
	if (block.has_value() && (result.trains.empty() || result.free)) {
		/* A block with an ordinary signal is taken as soon as there is any train in it. */
		result.trains.clear();
		at_goal = 0;
		FindTrainsInBlock(*block, v, result.trains);
		result.free = result.trains.empty();
		if (!result.trains.empty()) result.way = {block->tile, Train::Get(result.trains.front())->tile};
	}
	result.platforms = !result.trains.empty() && at_goal == result.trains.size();
	return result;
}

/* ---- Judging a train ---- */

/** Everything that is found out about trains at one moment. */
class Investigation {
public:
	Trouble Judge(const Train *v);

private:
	std::map<uint32_t, ChainLink> links; ///< What is known about trains on their own.
	std::map<uint32_t, Obstacles> obstacles; ///< What is in the way of trains that wait.
	std::map<uint32_t, Trouble> causes; ///< Why a train is the reason.

	const ChainLink &GetLink(uint32_t id);
	void FindNoWay(const Train *v, const TrackNode &start, const Goal &goal, Trouble &trouble);
	Trouble JudgeLoss(const Train *v);
};

/** Whether a train is at a station and waits there for more cargo. */
static bool IsWaitingForLoad(const Train *v)
{
	return v->current_order.IsType(OT_LOADING) && v->current_order.IsFullLoadOrder() && !v->vehicle_flags.Test(VehicleFlag::LoadingFinished);
}

/** Tell what a train that waits for a full load is waiting for. */
static void FillLoad(const Train *v, Trouble &trouble)
{
	auto [amount, capacity] = GetLoad(v);
	trouble.amount = amount;
	trouble.capacity = capacity;
	trouble.station = v->last_station_visited;
	uint most = 0;
	for (const Vehicle *u = v; u != nullptr; u = u->Next()) {
		if (u->cargo_cap <= most) continue;
		most = u->cargo_cap;
		trouble.cargo = u->cargo_type;
	}
}

/** Find out why there is no way to the next stop. */
void Investigation::FindNoWay(const Train *v, const TrackNode &start, const Goal &goal, Trouble &trouble)
{
	static constexpr RailTypes ALL{}; ///< This stands for no limit.
	std::array<TrackNode, 2> starts{start, GetBackNode(v)};

	/* Would it work without one-way signals, or if the train could use all track? */
	for (int test = 0; test < 3; test++) {
		TrackMap map(starts, v->owner, test == 0 ? v->compatible_railtypes : ALL, test == 1, goal);
		if (map.goal < 0) continue;
		for (int32_t i = map.goal; i >= 0; i = map.nodes[i].from) {
			const TrackNode &node = map.nodes[i].node;
			/* The one that is nearest to the train is found last. */
			if (test != 1 && HasOnewaySignalBlockingTrackdir(node.tile, node.td)) {
				trouble.kind = TroubleKind::OneWay;
				trouble.place = node.tile;
				trouble.way = map.GetWay(i);
			} else if (test != 0 && !v->compatible_railtypes.Test(GetTileRailType(node.tile))) {
				trouble.kind = TroubleKind::WrongTrack;
				trouble.place = node.tile;
				trouble.way = map.GetWay(i);
			}
		}
		if (trouble.place != INVALID_TILE) return;
	}

	/* Something is missing. Look where the track from both sides comes closest. */
	std::vector<TrackNode> others;
	if (goal.depot != INVALID_TILE) {
		others.push_back({goal.depot, DiagDirToDiagTrackdir(GetRailDepotDirection(goal.depot))});
	} else if (const BaseStation *st = BaseStation::GetIfValid(goal.station); st != nullptr) {
		for (TileIndex tile : st->spread) {
			if (!HasStationTileRail(tile) || GetStationIndex(tile) != st->index) continue;
			Track track = GetRailStationTrack(tile);
			others.push_back({tile, TrackToTrackdir(track)});
			others.push_back({tile, ReverseTrackdir(TrackToTrackdir(track))});
		}
	}
	if (others.empty()) return;
	auto nowhere = [](const TrackNode &) { return false; };
	TrackMap from(starts, v->owner, v->compatible_railtypes, true, nowhere), to(others, v->owner, v->compatible_railtypes, false, nowhere);
	auto get_ends = [](const TrackMap &map) {
		std::vector<int32_t> ends;
		for (int32_t i = 0; i < static_cast<int32_t>(map.nodes.size()) && ends.size() < 2000; i++) {
			if (map.nodes[i].dead_end) ends.push_back(i);
		}
		if (ends.empty()) ends.push_back(0);
		return ends;
	};
	uint best = UINT_MAX;
	const std::vector<int32_t> to_ends = get_ends(to);
	for (int32_t i : get_ends(from)) {
		for (int32_t j : to_ends) {
			uint distance = DistanceManhattan(from.nodes[i].node.tile, to.nodes[j].node.tile);
			if (distance >= best) continue;
			best = distance;
			trouble.kind = TroubleKind::Gap;
			trouble.place = from.nodes[i].node.tile;
			trouble.way = from.GetWay(i);
			trouble.amount = distance;
		}
	}
}

/** Find out what a train is doing. */
const ChainLink &Investigation::GetLink(uint32_t id)
{
	if (auto it = this->links.find(id); it != this->links.end()) return it->second;
	ChainLink &link = this->links[id];
	const Train *v = Train::Get(id);
	Trouble trouble{.cause = v->index, .place = v->GetMovingFront()->tile, .days = GetStandingDays(v)};
	auto blame = [&](TroubleKind kind) -> const ChainLink & {
		trouble.kind = kind;
		link.state = ChainLink::State::Cause;
		this->causes[id] = std::move(trouble);
		return link;
	};

	if (v->vehstatus.Test(VehState::Crashed)) return blame(TroubleKind::Crashed);
	if (v->vehstatus.Test(VehState::Stopped)) return blame(v->IsChainInDepot() ? TroubleKind::InDepot : TroubleKind::Stopped);
	if (v->gcache.cached_power == 0) return blame(TroubleKind::NoPower);
	if (v->breakdown_ctr == 1) return blame(TroubleKind::BrokenDown);
	if (v->current_order.IsType(OT_LOADING)) {
		if (!IsWaitingForLoad(v) || trouble.days < LOADING_DAYS) return link;
		FillLoad(v, trouble);
		return blame(TroubleKind::FullLoad);
	}
	bool lost = v->vehicle_flags.Test(VehicleFlag::PathfinderLost);
	if (!lost && trouble.days < STANDING_DAYS && v->cur_speed > 0 && GetTravelDays(v) < AIMLESS_DAYS) return link;
	if (v->IsInDepot() && v->IsWaitingForUnbunching()) return link;

	Goal goal = GetGoal(v);
	if (!goal.IsValid()) return blame(TroubleKind::FewOrders);

	/* What it has reserved already is free. */
	TrackNode start = GetFrontNode(v);
	if (PBSTileInfo end = FollowTrainReservation(v); end.tile != INVALID_TILE) start = {end.tile, end.trackdir};
	TrackMap map({&start, 1}, v->owner, v->compatible_railtypes, true, goal);
	if (map.goal < 0) {
		start = GetBackNode(v);
		map = TrackMap({&start, 1}, v->owner, v->compatible_railtypes, true, goal);
	}
	if (map.goal < 0) {
		/* Some depots are joined to one side of the line only; the train turns around at the next station then. */
		if (!lost && trouble.days < STANDING_DAYS && GetTravelDays(v) < AIMLESS_DAYS) return link;
		trouble.station = goal.station;
		trouble.kind = TroubleKind::Lost;
		trouble.place = INVALID_TILE;
		if (map.nodes.size() < TrackMap::MAX_NODES) this->FindNoWay(v, GetFrontNode(v), goal, trouble);
		if (trouble.place == INVALID_TILE) trouble.place = v->GetMovingFront()->tile;
		return blame(trouble.kind);
	}
	if (trouble.days < STANDING_DAYS) {
		/* In front of ordinary signals trains turn around again and again. They move, but do not get anywhere. */
		uint days = GetTravelDays(v);
		if (days < AIMLESS_DAYS + 3 * map.nodes[map.goal].dist / TrackMap::STRAIGHT) return link;
		Obstacles found;
		for (TileIndex tile : map.GetWay(map.goal)) {
			for (const Vehicle *u : VehiclesOnTile(tile)) {
				if (u->type != VehicleType::Train || u->First() == v || IsRailDepotTile(tile)) continue;
				const Train *other = Train::From(u)->First();
				if (GetStandingDays(other) < STANDING_DAYS && GetTravelDays(other) < AIMLESS_DAYS) continue;
				if (std::ranges::find(found.trains, other->index) != found.trains.end()) continue;
				if (found.trains.empty()) {
					found.way = map.GetWay(map.goal);
					found.way.erase(std::ranges::find(found.way, tile) + 1, found.way.end());
				}
				found.trains.push_back(other->index);
			}
		}
		if (found.trains.empty()) return link;
		link.state = ChainLink::State::Waits;
		for (VehicleID other : found.trains) link.blockers.push_back(other.base());
		this->obstacles[id] = std::move(found);
		return link;
	}
	/* At the goal already, for example just arriving. */
	if (map.goal == 0) return link;

	Obstacles found = FindObstacles(v, map);
	if (found.trains.empty() && found.free) return link;
	link.state = ChainLink::State::Waits;
	for (VehicleID other : found.trains) link.blockers.push_back(other.base());
	this->obstacles[id] = std::move(found);
	return link;
}

/** Find out why a train loses money. */
Trouble Investigation::JudgeLoss(const Train *v)
{
	Trouble trouble{.kind = TroubleKind::Loses, .mark = true, .train = v->index, .cause = v->index, .place = v->GetMovingFront()->tile};

	uint distance = 0;
	for (const Order &a : v->Orders()) {
		if (!a.IsType(OT_GOTO_STATION)) continue;
		for (const Order &b : v->Orders()) {
			if (b.IsType(OT_GOTO_STATION)) distance = std::max(distance, DistanceManhattan(Station::Get(a.GetDestination().ToStationID())->xy, Station::Get(b.GetDestination().ToStationID())->xy));
		}
	}
	auto it = _notes.find(v->index);
	if (it != _notes.end() && it->second.samples >= MIN_SAMPLES) {
		const TrainNote &note = it->second;
		uint waiting = note.waiting * 100 / note.samples, standing = note.standing * 100 / note.samples, load = note.travelling > 0 ? note.load / note.travelling : 0;
		if (waiting >= 30) {
			trouble.kind = TroubleKind::LosesWaiting;
			trouble.amount = waiting;
			return trouble;
		}
		/* Many trains carry something in one direction only. */
		if (load < 30) {
			trouble.kind = TroubleKind::LosesEmpty;
			trouble.amount = load;
			return trouble;
		}
		if (distance >= SHORT_TRIP && standing >= 60) {
			trouble.kind = TroubleKind::LosesStanding;
			trouble.amount = standing;
			return trouble;
		}
	}
	if (distance < SHORT_TRIP) {
		trouble.kind = TroubleKind::LosesShort;
		trouble.amount = distance;
	}
	return trouble;
}

/** Find out what is wrong with a train. */
Trouble Investigation::Judge(const Train *v)
{
	Trouble trouble{.train = v->index, .cause = v->index, .place = v->GetMovingFront()->tile, .days = GetStandingDays(v)};
	uint days = trouble.days;

	bool stands = v->vehstatus.Any({VehState::Stopped, VehState::Crashed});
	if (!stands) {
		uint stops = 0;
		for (const Order &order : v->Orders()) {
			if (!order.IsType(OT_GOTO_STATION)) continue;
			stops++;
			const Station *st = Station::GetIfValid(order.GetDestination().ToStationID());
			if (st != nullptr && CanVehicleUseStation(v, st)) continue;
			trouble.kind = TroubleKind::BadOrder;
			trouble.station = order.GetDestination().ToStationID();
			if (st != nullptr) trouble.place = st->xy;
			trouble.mark = true;
			return trouble;
		}
		if (stops < 2) {
			trouble.kind = TroubleKind::FewOrders;
			trouble.mark = true;
			return trouble;
		}
	}

	auto get = [this](uint32_t id) -> const ChainLink & { return this->GetLink(id); };
	ChainRoot root = FindChainRoot(v->index.base(), get);
	const ChainLink &link = this->GetLink(v->index.base());
	auto obstacle = this->obstacles.find(v->index.base());
	if (link.state == ChainLink::State::Waits && days < STANDING_DAYS) days = trouble.days = GetTravelDays(v);

	switch (root.kind) {
		case ChainRoot::Kind::Fine:
			if (link.state != ChainLink::State::Waits) break;
			trouble.kind = TroubleKind::Waiting;
			trouble.cause = static_cast<VehicleID>(root.train);
			trouble.way = obstacle->second.way;
			trouble.place = Train::Get(root.train)->GetMovingFront()->tile;
			if (obstacle->second.platforms && days >= LOADING_DAYS) {
				trouble.kind = TroubleKind::Platforms;
				trouble.station = GetGoal(v).station;
				trouble.mark = true;
			}
			return trouble;

		case ChainRoot::Kind::Cause:
			trouble = this->causes.at(root.train);
			trouble.train = v->index;
			trouble.days = days;
			if (link.state == ChainLink::State::Waits) {
				trouble.way = obstacle->second.way;
				trouble.held_up = {v->index};
			}
			switch (trouble.kind) {
				/* These solve themselves, or are what the player wanted. */
				case TroubleKind::Crashed: case TroubleKind::BrokenDown: case TroubleKind::InDepot: break;
				case TroubleKind::NoPower: case TroubleKind::FewOrders: trouble.mark = true; break;
				case TroubleKind::Gap: case TroubleKind::OneWay: case TroubleKind::WrongTrack: case TroubleKind::Lost: trouble.mark = std::max(days, GetTravelDays(v)) >= TROUBLE_DAYS; break;
				case TroubleKind::FullLoad: trouble.mark = !trouble.held_up.empty() && days >= TROUBLE_DAYS; break;
				default: trouble.mark = days >= TROUBLE_DAYS; break;
			}
			return trouble;

		case ChainRoot::Kind::Circle: {
			trouble.kind = TroubleKind::Circle;
			trouble.cause = static_cast<VehicleID>(root.train);
			trouble.place = Train::Get(root.train)->GetMovingFront()->tile;
			trouble.way = obstacle->second.way;
			trouble.mark = days >= TROUBLE_DAYS;
			trouble.held_up = {v->index};
			for (uint32_t id : root.circle) {
				const Train *other = Train::Get(id);
				if (static_cast<VehicleID>(id) != v->index) trouble.held_up.push_back(other->index);
				if (trouble.turn != VehicleID::Invalid() || other->owner != v->owner || other->IsInDepot()) continue;
				/* Turning around only helps when it can get somewhere then. */
				TrackNode start = GetBackNode(other);
				TrackMap map({&start, 1}, other->owner, other->compatible_railtypes, true, GetGoal(other));
				if (map.goal <= 0) continue;
				if (Obstacles found = FindObstacles(other, map); found.free) trouble.turn = other->index;
			}
			return trouble;
		}

		case ChainRoot::Kind::Unclear:
			trouble.kind = TroubleKind::Unclear;
			trouble.station = GetGoal(v).station;
			trouble.cause = static_cast<VehicleID>(root.train);
			trouble.mark = days >= LOADING_DAYS;
			return trouble;
	}

	if (IsWaitingForLoad(v)) {
		trouble.kind = TroubleKind::FullLoad;
		FillLoad(v, trouble);
		return trouble;
	}
	if (v->economy_age.base() > 2 * EconomyTime::DAYS_IN_YEAR && v->GetDisplayProfitLastYear() < 0) return this->JudgeLoss(v);
	if (v->max_age > 0 && v->age >= v->max_age) {
		trouble.kind = TroubleKind::Old;
	} else if (_settings_game.difficulty.vehicle_breakdowns != VehicleBreakdowns::None && v->breakdowns_since_last_service >= 3) {
		trouble.kind = TroubleKind::Unreliable;
	}
	return trouble;
}

/**
 * Find out what is wrong with a train.
 * @param train The train.
 */
Trouble FindTrouble(VehicleID train)
{
	const Train *v = Train::GetIfValid(train);
	if (v == nullptr || !v->IsFrontEngine()) return {};
	return Investigation{}.Judge(v);
}

/** Get the stations in the orders of any vehicle. */
static std::set<StationID> GetServedStations()
{
	std::set<StationID> served;
	for (const Vehicle *v : Vehicle::Iterate()) {
		/* Vehicles with the same orders share them. */
		if (!v->IsPrimaryVehicle() || v->orders == nullptr || v->FirstShared() != v) continue;
		for (const Order &order : v->Orders()) {
			if (order.IsType(OT_GOTO_STATION)) served.insert(order.GetDestination().ToStationID());
		}
	}
	return served;
}

/** Find out whether a station is forgotten. */
static Trouble JudgeStation(const Station *st, const std::set<StationID> &served)
{
	Trouble trouble{.station = st->index, .place = st->xy};
	if (!st->facilities.Test(StationFacility::Train) || served.contains(st->index)) return trouble;
	for (const CargoSpec *cs : CargoSpec::Iterate()) {
		const GoodsEntry &ge = st->goods[cs->Index()];
		if (!ge.HasRating() || ge.AvailableCount() <= trouble.amount) continue;
		trouble.kind = TroubleKind::Unserved;
		trouble.mark = true;
		trouble.cargo = cs->Index();
		trouble.amount = ge.AvailableCount();
	}
	return trouble;
}

/**
 * Find out what is wrong with a station.
 * @param station The station.
 */
Trouble FindTrouble(StationID station)
{
	const Station *st = Station::GetIfValid(station);
	if (st == nullptr) return {};
	return JudgeStation(st, GetServedStations());
}

/* ---- Everything that is wrong ---- */

/** Get how bad something is. */
static uint GetWeight(const Trouble &trouble)
{
	uint weight = static_cast<uint>(trouble.held_up.size()) * 100 + std::min(trouble.days, 99U);
	if (trouble.kind == TroubleKind::Unserved || trouble.IsLoss()) return weight;
	return weight + 100;
}

/** Add a problem, or add the train to one with the same reason. */
static void AddTrouble(std::vector<Trouble> &troubles, Trouble &&trouble)
{
	auto same = std::ranges::find_if(troubles, [&](const Trouble &t) {
		if (t.kind != trouble.kind || t.train == VehicleID::Invalid() || trouble.train == VehicleID::Invalid()) return false;
		if (t.kind == TroubleKind::Platforms) return t.station == trouble.station;
		return t.cause == trouble.cause;
	});
	if (same == troubles.end()) {
		troubles.push_back(std::move(trouble));
		return;
	}
	for (VehicleID id : trouble.held_up) {
		if (std::ranges::find(same->held_up, id) == same->held_up.end()) same->held_up.push_back(id);
	}
	/* The one that has been waiting longest tells most. */
	if (trouble.days <= same->days) return;
	std::swap(trouble.held_up, same->held_up);
	trouble.mark |= same->mark;
	*same = std::move(trouble);
}

/** Get what is wrong at the moment, worst first. */
std::span<const Trouble> GetTroubles()
{
	return _troubles;
}

/** Looks at all trains and stations, a few at a time. */
struct TroubleRound {
	CompanyID company = CompanyID::Invalid(); ///< Whose trains.
	std::vector<VehicleID> trains; ///< The trains that are left.
	std::vector<Trouble> found; ///< What was found so far.
	Investigation investigation; ///< What is known about trains.
	bool active = false; ///< Whether this has begun.
};

static TroubleRound _round; ///< The current round.

/**
 * Look for everything that is wrong.
 * @param company Whose trains and stations to look at.
 * @param at_once Whether to finish now, instead of doing only a small part.
 * @return Whether everything was looked at.
 */
bool UpdateTroubles(CompanyID company, bool at_once)
{
	static constexpr std::chrono::microseconds STEP_TIME{1500};
	if (!_round.active || _round.company != company || at_once) {
		_round = {};
		_round.active = true;
		_round.company = company;
		for (const Train *v : Train::Iterate()) {
			if (v->IsFrontEngine() && v->owner == company) _round.trains.push_back(v->index);
		}
	}

	auto begin = std::chrono::steady_clock::now();
	/* What was found out about other trains is only valid for this moment. */
	_round.investigation = {};
	while (!_round.trains.empty()) {
		VehicleID id = _round.trains.back();
		_round.trains.pop_back();
		const Train *v = Train::GetIfValid(id);
		if (v == nullptr || !v->IsFrontEngine() || v->owner != company) continue;
		Trouble trouble = _round.investigation.Judge(v);
		if (trouble.mark || trouble.kind == TroubleKind::Old || trouble.kind == TroubleKind::Unreliable) AddTrouble(_round.found, std::move(trouble));
		if (!at_once && std::chrono::steady_clock::now() - begin > STEP_TIME) return false;
	}

	const std::set<StationID> served = GetServedStations();
	for (const Station *st : Station::Iterate()) {
		if (st->owner != company) continue;
		if (Trouble trouble = JudgeStation(st, served); trouble.mark) _round.found.push_back(std::move(trouble));
	}
	std::ranges::stable_sort(_round.found, std::greater{}, [](const Trouble &t) { return std::pair(t.mark, GetWeight(t)); });
	_troubles = std::move(_round.found);
	_round = {};
	return true;
}

/* ---- Helping ---- */

/** Get the order after the current one, for leaving a station early. */
static VehicleOrderID GetNextOrder(const Train *v)
{
	return (v->cur_real_order_index + 1) % v->GetNumOrders();
}

/**
 * Give the command for a remedy.
 * @param test Whether to only find out whether that is possible.
 * @return Whether it is, or was, possible.
 */
static bool GiveRemedy(const Trouble &trouble, TroubleRemedy remedy, bool test)
{
	const Train *v = Train::GetIfValid(remedy == TroubleRemedy::Turn ? trouble.turn : trouble.cause);
	if (v == nullptr || !v->IsFrontEngine() || v->owner != _local_company) return false;
	Backup<CompanyID> cur_company(_current_company, _local_company);
	bool result = false;
	switch (remedy) {
		case TroubleRemedy::Start:
			if (!v->vehstatus.Test(VehState::Stopped)) break;
			result = test ? Command<Commands::StartStopVehicle>::Do({}, v->index, false).Succeeded() :
					Command<Commands::StartStopVehicle>::Post(STR_ERROR_CAN_T_STOP_START_TRAIN, v->tile, v->index, false);
			break;

		case TroubleRemedy::Leave:
			if (!IsWaitingForLoad(v) || v->GetNumOrders() < 2) break;
			result = test ? Command<Commands::SkipToOrder>::Do({}, v->index, GetNextOrder(v)).Succeeded() :
					Command<Commands::SkipToOrder>::Post(STR_ERROR_CAN_T_SKIP_TO_ORDER, v->tile, v->index, GetNextOrder(v));
			break;

		case TroubleRemedy::Turn:
			result = test ? Command<Commands::ReverseTrainDirection>::Do({}, v->index, false).Succeeded() :
					Command<Commands::ReverseTrainDirection>::Post(STR_ERROR_CAN_T_REVERSE_DIRECTION_TRAIN, v->tile, v->index, false);
			break;

		case TroubleRemedy::Service:
		case TroubleRemedy::Depot: {
			/* Giving the command again would cancel it. */
			if (v->current_order.IsType(OT_GOTO_DEPOT)) break;
			DepotCommandFlags flags = remedy == TroubleRemedy::Service ? DepotCommandFlag::Service : DepotCommandFlags{};
			result = test ? Command<Commands::SendVehicleToDepot>::Do({}, v->index, flags, {}).Succeeded() :
					Command<Commands::SendVehicleToDepot>::Post(STR_ERROR_CAN_T_SEND_TRAIN_TO_DEPOT, v->index, flags, {});
			break;
		}
	}
	cur_company.Restore();
	return result;
}

/** Get what may help, if there is anything that is possible now. */
std::optional<TroubleRemedy> GetRemedy(const Trouble &trouble)
{
	std::optional<TroubleRemedy> remedy;
	switch (trouble.kind) {
		case TroubleKind::Stopped: case TroubleKind::InDepot: remedy = TroubleRemedy::Start; break;
		case TroubleKind::FullLoad: remedy = TroubleRemedy::Leave; break;
		case TroubleKind::Circle: remedy = TroubleRemedy::Turn; break;
		case TroubleKind::Unreliable: remedy = TroubleRemedy::Service; break;
		case TroubleKind::Old: remedy = TroubleRemedy::Depot; break;
		default: return std::nullopt;
	}
	if (!GiveRemedy(trouble, *remedy, true)) return std::nullopt;
	return remedy;
}

/**
 * Do what may help.
 * @return Whether the command was given.
 */
bool ApplyRemedy(const Trouble &trouble, TroubleRemedy remedy)
{
	return GiveRemedy(trouble, remedy, false);
}

/**
 * Print everything that is wrong, for testing.
 * @param company Whose trains to look at; has to be the local company for \a help.
 * @param help Whether to do what may help.
 */
void ConsoleWhatIsWrong(CompanyID company, bool help)
{
	static constexpr std::array<std::string_view, to_underlying(TroubleKind::End)> NAMES{
		"none", "waiting", "unclear", "stopped", "in_depot", "crashed", "broken_down", "no_power", "full_load", "circle", "platforms", "few_orders", "bad_order",
		"gap", "one_way", "wrong_track", "lost", "unreliable", "old", "loses_waiting", "loses_empty", "loses_short", "loses_standing", "loses", "unserved",
	};
	auto place = [](TileIndex tile) { return tile == INVALID_TILE ? std::string("none") : fmt::format("{}x{}", TileX(tile), TileY(tile)); };
	auto print = [&](std::string_view what, const Trouble &t) {
		std::optional<TroubleRemedy> remedy = GetRemedy(t);
		IConsolePrint(CC_DEFAULT, "{} kind {} mark {} train {} cause {} turn {} station {} place {} days {} under way {} amount {} of {} held {} way {} remedy {}", what, NAMES[to_underlying(t.kind)], t.mark,
				t.train, t.cause, t.turn, t.station, place(t.place), t.days, Train::IsValidID(t.train) ? GetTravelDays(Train::Get(t.train)) : 0, t.amount, t.capacity, t.held_up.size(), t.way.size(), remedy.has_value() ? to_underlying(*remedy) : -1);
	};
	for (const Train *v : Train::Iterate()) {
		if (v->IsFrontEngine() && v->owner == company) print("JUDGE", FindTrouble(v->index));
	}
	auto begin = std::chrono::steady_clock::now();
	UpdateTroubles(company, true);
	auto time = std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now() - begin);
	for (const Trouble &t : _troubles) print("TROUBLE", t);
	IConsolePrint(CC_DEFAULT, "TROUBLES {} us {}", _troubles.size(), time.count());
	if (!help) return;
	const std::vector<Trouble> troubles = _troubles;
	for (const Trouble &t : troubles) {
		if (std::optional<TroubleRemedy> remedy = GetRemedy(t); remedy.has_value()) IConsolePrint(CC_DEFAULT, "HELPED {} {}", t.cause, ApplyRemedy(t, *remedy));
	}
}
