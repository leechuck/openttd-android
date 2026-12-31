/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

/** @file overtaking.cpp Finds places where a second track would let fast trains pass slow ones. */

#include "stdafx.h"

#include <map>
#include <set>

#include "command_func.h"
#include "company_base.h"
#include "company_func.h"
#include "console_func.h"
#include "core/backup_type.hpp"
#include "map_func.h"
#include "overtaking.h"
#include "own_track.h"
#include "rail.h"
#include "rail_map.h"
#include "station_map.h"
#include "track_func.h"
#include "train.h"
#include "train_planner_build.h"
#include "train_route.h"
#include "tunnelbridge_map.h"

#include "safeguards.h"

/** The land beside a line. The new track meets other track only at the two switches. */
class LaneLand : public GameRouteLand {
	uint32_t first; ///< The switch where the tracks part.
	uint32_t last; ///< The switch where they meet again.

public:
	LaneLand(RailType railtype, uint speed, TileIndex first, TileIndex last) : GameRouteLand(railtype, speed), first(first.base()), last(last.base()) {}

	std::optional<uint32_t> GetTrackPrice(uint32_t cell, Track track) override
	{
		if (cell != this->first && cell != this->last && IsTileType(TileIndex{cell}, TileType::Railway)) return std::nullopt;
		return this->GameRouteLand::GetTrackPrice(cell, track);
	}

	bool CanReuse(uint32_t, Trackdir) override { return false; }
	std::optional<RouteSpan> GetReusedSpan(uint32_t, DiagDirection) override { return std::nullopt; }
};

/**
 * Get how long a second track has to be, so that a train gets past another one. In games with trains of 5 tiles, 40 tiles were
 * enough with twice the speed, and 60 with 1.4 times.
 * @param fast Speed of the fast train.
 * @param slow Speed of the slow train.
 * @return The length in tiles, or 0 if they are too similar.
 */
uint GetOvertakingLength(uint fast, uint slow)
{
	static constexpr uint WAY = 18; ///< How much further the fast train has to get.
	static constexpr uint SHORTEST = 40, LONGEST = 80;
	if (slow == 0 || fast * 10 < slow * 13) return 0;
	return Clamp(CeilDiv(WAY * fast, fast - slow), SHORTEST, LONGEST);
}

/** Get the speed a train can have on some track. */
static uint GetTrainSpeed(const Train *v, RailType railtype)
{
	uint speed = v->vcache.cached_max_speed, limit = GetRailTypeInfo(railtype)->max_speed;
	return limit == 0 ? speed : std::min(speed, limit);
}

/** Whether trains wait at a signal here for the way ahead. */
static bool HasOneWaySignal(const TrackNode &node)
{
	Track track = TrackdirToTrack(node.td);
	return IsPlainRailTile(node.tile) && HasSignalOnTrack(node.tile, track) && HasSignalOnTrackdir(node.tile, node.td) && GetSignalType(node.tile, track) == SignalType::PathOneWay;
}

/** Whether the track goes straight on for these pieces, without anything else on the first two. */
static bool IsSwitchPlace(std::span<const TrackNode> way)
{
	for (const TrackNode &node : way) {
		if (!IsPlainRailTile(node.tile) || !IsDiagonalTrackdir(node.td) || node.td != way.front().td) return false;
	}
	return DistanceManhattan(way.front().tile, way.back().tile) == way.size() - 1 && !HasSignals(way[1].tile);
}

/**
 * Whether trains can choose between two tracks already.
 * @param before The piece before the first switch.
 * @param first The piece on the first switch, on the way of a train.
 * @param last The tile of the second switch.
 * @param limit How far to follow the other track.
 */
static bool HasOtherLane(const TrackNode &before, const TrackNode &first, TileIndex last, RailTypes railtypes, size_t limit)
{
	for (Trackdir td : FollowRails(before, _local_company, railtypes).trackdirs) {
		if (td == first.td) continue;
		TrackNode node{first.tile, td};
		for (size_t i = 0; i < limit; i++) {
			TrackStepResult step = FollowRails(node, _local_company, railtypes);
			if (step.tile == last) return true;
			if (step.tile == INVALID_TILE || step.trackdirs.Count() != 1 || IsTileType(step.tile, TileType::Station)) break;
			node = {step.tile, *step.trackdirs.begin()};
			if (GetOwnTrackBits(node.tile).Count() != 1 || HasOnewaySignalBlockingTrackdir(node.tile, node.td)) break;
		}
	}
	return false;
}

/**
 * Choose some places for a second track along a line without switches.
 * @param way The line.
 * @param users Speeds of the trains there, the slowest first.
 * @param place Number of this line.
 */
void OvertakingPlanner::AddPlaces(std::span<const TrackNode> way, const std::vector<std::pair<uint, VehicleID>> &users, uint place)
{
	auto [slow_speed, slow] = users.front();
	auto [fast_speed, fast] = users.back();
	if (this->any_speed) fast_speed = slow_speed * 2;
	uint wanted = GetOvertakingLength(fast_speed, slow_speed);
	if (wanted == 0) return;

	std::vector<uint> position{0}; // In 1/100 of a tile.
	for (size_t i = 1; i < way.size(); i++) {
		uint steps = DistanceManhattan(way[i - 1].tile, way[i].tile);
		position.push_back(position.back() + (IsDiagonalTrackdir(way[i].td) ? 100 : 50) + (steps - 1) * 100);
	}
	/* The new switches are directly behind signals. So no train ever waits on them, and the old track needs no other signals. */
	std::vector<size_t> switches;
	for (size_t i = 0; i + 2 < way.size(); i++) {
		if (HasOneWaySignal(way[i]) && IsSwitchPlace(way.subspan(i, 3)) && this->own[GetTileRailType(way[i].tile)]->CanConnect(way[i + 1].tile)) switches.push_back(i);
	}
	std::vector<std::pair<size_t, size_t>> choices;
	for (size_t i : switches) {
		auto end = std::ranges::find_if(switches, [&](size_t j) { return j > i && position[j] >= position[i] + wanted * 100; });
		if (end != switches.end()) choices.emplace_back(i, *end);
	}
	if (choices.empty()) return;

	uint train = 1, fast_trains = 0, slow_trains = 0;
	for (auto [speed, id] : users) {
		train = std::max(train, CeilDiv(Train::Get(id)->gcache.cached_total_length, TILE_SIZE));
		if (GetOvertakingLength(speed, slow_speed) > 0) fast_trains++;
		if (GetOvertakingLength(fast_speed, speed) > 0) slow_trains++;
	}
	std::set<size_t> tried;
	for (size_t quarter : {2, 1, 3}) {
		size_t index = choices.size() * quarter / 4;
		if (!tried.insert(index).second) continue;
		auto [begin, end] = choices[index];
		this->candidates.push_back({{way.begin() + begin, way.begin() + end + 3}, fast, slow, fast_speed, slow_speed, train, std::min(fast_trains, slow_trains), place});
	}
}

/**
 * Look at all trains of the player.
 * @param any_speed For testing: whether trains of the same speed are good enough.
 */
void OvertakingPlanner::Start(bool any_speed)
{
	this->any_speed = any_speed;
	static constexpr size_t MAX_CANDIDATES = 12; ///< How many searches to try.
	this->own.clear();
	this->candidates.clear();
	this->search.reset();
	this->land.reset();
	this->plan.reset();
	if (!Company::IsValidID(_local_company)) return;
	AutoRestoreBackup cur_company(_current_company, _local_company);

	/* Where all trains go. Many have the same orders. */
	std::map<std::pair<const void *, RailTypes>, std::vector<std::vector<TrackNode>>> ways;
	std::unordered_map<uint64_t, std::vector<std::pair<uint, VehicleID>>> users;
	for (const Train *v : Train::Iterate()) {
		if (!v->IsFrontEngine() || v->owner != _local_company || v->orders == nullptr || v->vehstatus.Any({VehState::Crashed, VehState::Stopped})) continue;
		auto [it, is_new] = ways.try_emplace({v->orders, v->compatible_railtypes});
		if (is_new) it->second = GetRouteLegs(v);
		std::set<uint64_t> seen;
		for (const std::vector<TrackNode> &way : it->second) {
			for (const TrackNode &node : way) {
				if (IsPlainRailTile(node.tile) && seen.insert(node.Key()).second) users[node.Key()].emplace_back(GetTrainSpeed(v, GetRailType(node.tile)), v->index);
			}
		}
	}
	if (users.empty()) return;

	auto get_own = [this](RailType railtype) -> const OwnTrack & {
		auto &own = this->own[railtype];
		if (own == nullptr) own = std::make_unique<OwnTrack>(railtype);
		return *own;
	};
	auto is_line = [&](const TrackNode &node) {
		if (GetOwnTrackBits(node.tile).Count() != 1 || IsTileType(node.tile, TileType::Station) || IsRailDepotTile(node.tile)) return false;
		const OwnTrack &own = get_own(GetTileRailType(node.tile));
		return own.GetUse(node.tile) == TrackUse::OneWay && own.CanFollow(node.tile, node.td);
	};
	std::set<uint64_t> done;
	uint place = 0;
	for (const auto &[key, legs] : ways) {
		for (const std::vector<TrackNode> &way : legs) {
			std::vector<std::pair<size_t, size_t>> lines;
			bool has_lane = false;
			for (size_t i = 0; i < way.size(); i++) {
				if (!is_line(way[i])) continue;
				size_t begin = i;
				while (i < way.size() && is_line(way[i]) && GetTileRailType(way[i].tile) == GetTileRailType(way[begin].tile)) i++;
				lines.emplace_back(begin, i);
				/* One is enough between two stations. */
				static constexpr size_t LANE = 25;
				if (i - begin >= LANE && begin >= 2 && i < way.size()) has_lane |= HasOtherLane(way[begin - 2], way[begin - 1], way[i].tile, key.second, 2 * (i - begin) + 20);
			}
			if (has_lane) continue;
			for (auto [begin, end] : lines) {
				/* All trains go all along it, as there are no switches. */
				auto plain = std::find_if(way.begin() + begin, way.begin() + end, [](const TrackNode &node) { return IsPlainRailTile(node.tile); });
				if (plain == way.begin() + end || !done.insert(plain->Key()).second) continue;
				auto &trains = users[plain->Key()];
				if (trains.empty() || (trains.size() < 2 && !any_speed)) continue;
				std::ranges::sort(trains);
				this->AddPlaces(std::span(way).subspan(begin, end - begin), trains, place++);
			}
		}
	}
	/* The first ones are the most useful. */
	std::ranges::stable_sort(this->candidates, [](const Candidate &a, const Candidate &b) { return std::tie(b.score, a.place) < std::tie(a.score, b.place); });
	if (this->candidates.size() > MAX_CANDIDATES) this->candidates.resize(MAX_CANDIDATES, this->candidates.front());
	std::ranges::reverse(this->candidates);
}

/** Begin the search for the last one of #candidates. Returns whether the track is still there. */
bool OvertakingPlanner::Begin()
{
	const Candidate &c = this->candidates.back();
	if (std::ranges::any_of(c.way, [](const TrackNode &node) { return !GetOwnTrackBits(node.tile).Test(TrackdirToTrack(node.td)); })) return false;
	RailType railtype = GetTileRailType(c.way.front().tile);
	const TrackNode &before = c.way.front(), &after = c.way.back();
	this->land = std::make_unique<LaneLand>(railtype, c.fast_speed, c.way[1].tile, c.way[c.way.size() - 2].tile);
	this->land->SetReuse(this->own[railtype].get(), TrackUse::OneWay, 0);
	std::vector<RoutePiece> old;
	for (const TrackNode &node : c.way) old.push_back({.cell = node.tile.base(), .end = node.tile.base(), .trackdir = node.td, .reused = true});
	this->land->TakeLine(old, true);
	static constexpr size_t MAX_VISITED = 300000; ///< It is not far.
	this->search = std::make_unique<RouteSearch>(*this->land, RouteWeights{}, std::vector<RouteEnd>{{before.tile.base(), TrackdirToExitdir(before.td)}}, std::vector<RouteEnd>{{after.tile.base(), TrackdirToExitdir(after.td)}}, std::vector<uint32_t>{}, MAX_VISITED);
	return true;
}

/** Make a plan of the way that was found, if it is good enough. */
void OvertakingPlanner::Finish(const RouteResult &found)
{
	const Candidate &c = this->candidates.back();
	const std::vector<RoutePiece> &pieces = found.pieces;
	const uint32_t first = c.way[1].tile.base(), last = c.way[c.way.size() - 2].tile.base();
	if (pieces.size() < 3 || pieces.front().cell != first || pieces.back().cell != last || pieces.front().kind != RoutePieceKind::Track || pieces.back().kind != RoutePieceKind::Track) return;

	/* Trains would not take a long way around. */
	uint old_length = 0;
	for (size_t i = 1; i + 1 < c.way.size(); i++) old_length += (IsDiagonalTrackdir(c.way[i].td) ? 100 : 50) + (DistanceManhattan(c.way[i - 1].tile, c.way[i].tile) - 1) * 100;
	if (found.length > old_length + std::max(300U, old_length / 16)) return;

	OvertakingPlan result{.fast = c.fast, .slow = c.slow, .fast_speed = c.fast_speed, .slow_speed = c.slow_speed, .length = found.length / 100, .middle = TileIndex{pieces[pieces.size() / 2].cell}};
	result.track.railtype = GetTileRailType(c.way.front().tile);
	result.track.pieces = pieces;
	result.track.first = pieces.size();
	for (RoutePiece &piece : result.track.pieces) {
		piece.joins = piece.cell == first || piece.cell == last;
		uint inside = DistanceManhattan(TileIndex{piece.cell}, TileIndex{piece.end});
		result.track.bridges.push_back(piece.kind == RoutePieceKind::Bridge ? this->land->GetBridgeType(inside - 1).value_or(BridgeType{0}) : BridgeType{0});
	}

	/* A whole train fits between two signals, and the last one is directly before the switch. */
	const uint train = std::max<uint>(c.train, RoutePlanner::LENGTH) * 100;
	uint since = 0, rest = 0;
	std::vector<std::pair<uint, size_t>> signals; // Distance since the one before, and the piece.
	std::optional<std::pair<uint, size_t>> latest;
	for (size_t i = 1; i + 1 < pieces.size(); i++) {
		const RoutePiece &piece = pieces[i];
		bool is_track = piece.kind == RoutePieceKind::Track;
		uint length = is_track ? (IsDiagonalTrackdir(piece.trackdir) ? 100 : 50) : (DistanceManhattan(TileIndex{piece.cell}, TileIndex{piece.end}) + 1) * 100;
		since += length;
		rest += length;
		if (!is_track || !(IsTileType(TileIndex{piece.cell}, TileType::Clear) || IsTileType(TileIndex{piece.cell}, TileType::Trees))) continue;
		latest = {since, i};
		rest = 0;
		if (since < train) continue;
		signals.push_back(*latest);
		since = 0;
	}
	if (!latest.has_value() || signals.empty() || rest > 200) return;
	if (signals.back().second != latest->second) {
		if (latest->first < train && signals.size() > 1) signals.pop_back();
		signals.push_back(*latest);
	}
	for (auto [distance, i] : signals) result.track.signals.push_back({pieces[i].cell, pieces[i].trackdir});

	CommandCost cost = CheckPlannedTrack(result.track);
	if (cost.Failed()) return;
	result.price = cost.GetCost();
	if (!this->plan.has_value() || result.price < this->plan->price) this->plan = std::move(result);
}

/**
 * Go on with the search.
 * @param time How long.
 * @return Whether everything is done.
 */
bool OvertakingPlanner::Step(std::chrono::microseconds time)
{
	AutoRestoreBackup cur_company(_current_company, _local_company);
	auto end = std::chrono::steady_clock::now() + time;
	while (!this->candidates.empty()) {
		uint place = this->candidates.back().place;
		RouteStatus status = this->search != nullptr || this->Begin() ? this->search->Step(200) : RouteStatus::NoWay;
		if (status == RouteStatus::Found) this->Finish(this->search->GetResult());
		if (status != RouteStatus::Searching) {
			this->search.reset();
			this->candidates.pop_back();
			/* Only other possibilities for the same place could be better. */
			if (this->plan.has_value() && !this->candidates.empty() && this->candidates.back().place != place) this->candidates.clear();
		}
		if (std::chrono::steady_clock::now() >= end) break;
	}
	return this->candidates.empty();
}

/**
 * Print where a second track would be useful, for testing.
 * @param build Whether to build it.
 * @param any_speed Whether trains of the same speed are good enough.
 */
void ConsoleOvertaking(bool build, bool any_speed)
{
	auto now = []() { return std::chrono::steady_clock::now(); };
	auto ms = [](auto time) { return std::chrono::duration_cast<std::chrono::milliseconds>(time).count(); };
	auto start = now();
	OvertakingPlanner planner;
	planner.Start(any_speed);
	auto first = now() - start;
	size_t candidates = planner.GetCandidates();
	while (!planner.Step(std::chrono::milliseconds(4))) {}
	if (!planner.GetPlan().has_value()) {
		IConsolePrint(CC_DEFAULT, "OVERTAKE none candidates {} ms {} {}", candidates, ms(first), ms(now() - start));
		return;
	}
	const OvertakingPlan &plan = *planner.GetPlan();
	TileIndex a{plan.track.pieces.front().cell}, b{plan.track.pieces.back().cell};
	Money before = Company::Get(_local_company)->money;
	bool ok = build && BuildPlannedTrack(plan.track, plan.price);
	bool built = ok && IsPlannedTrackBuilt(plan.track) && ArePlannedSignalsBuilt(plan.track);
	IConsolePrint(CC_DEFAULT, "OVERTAKE from {}x{} to {}x{} length {} speeds {} {} price {} signals {} candidates {} ms {} {} begun {} built {} paid {}", TileX(a), TileY(a), TileX(b), TileY(b), plan.length, plan.fast_speed, plan.slow_speed,
			static_cast<int64_t>(plan.price), plan.track.signals.size(), candidates, ms(first), ms(now() - start), ok, built, static_cast<int64_t>(before - Company::Get(_local_company)->money));
}
