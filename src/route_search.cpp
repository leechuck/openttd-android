/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

/** @file route_search.cpp Finds a good way for a new railway line. */

#include "stdafx.h"

#include "core/math_func.hpp"
#include "direction_func.h"
#include "map_func.h"
#include "route_search.h"
#include "track_func.h"

#include "safeguards.h"

static constexpr uint32_t WEIGHT_SUM = 256; ///< Sum of the weights.
static constexpr uint32_t MIN_WEIGHT = 2; ///< Everything counts a little, to choose sensibly between equal ways.
static constexpr uint32_t STRAIGHT = 100; ///< Length of a tile along an axis.
static constexpr uint32_t HALF = 71; ///< Length of a piece of track that cuts off a corner.
static constexpr uint32_t TIME_CURVE = 50; ///< Extra time for a curve.
static constexpr uint32_t TIME_CLIMB = 150; ///< Extra time for going up one level.
static constexpr uint32_t MAX_PRICE_MEASURE = 2000 * STRAIGHT; ///< Limit, so sums stay small enough.

/** Get the direction of a train on a piece of track. */
Direction TrackdirToDirection(Trackdir td)
{
	switch (td) {
		case Trackdir::X_NE: return Direction::NE;
		case Trackdir::Y_SE: return Direction::SE;
		case Trackdir::Upper_E: case Trackdir::Lower_E: return Direction::E;
		case Trackdir::Left_S: case Trackdir::Right_S: return Direction::S;
		case Trackdir::X_SW: return Direction::SW;
		case Trackdir::Y_NW: return Direction::NW;
		case Trackdir::Upper_W: case Trackdir::Lower_W: return Direction::W;
		case Trackdir::Left_N: case Trackdir::Right_N: return Direction::N;
		default: NOT_REACHED();
	}
}

/**
 * Prepare a search.
 * @param land The land. Has to exist as long as the search.
 * @param weights What is important.
 * @param from Where the line can begin.
 * @param to Where the line can end.
 * @param pins Tiles the line has to go through, in this order.
 * @param max_visited When to give up.
 */
RouteSearch::RouteSearch(RouteLand &land, RouteWeights weights, std::vector<RouteEnd> from, std::vector<RouteEnd> to, std::vector<uint32_t> pins, size_t max_visited) :
	land(land), from(std::move(from)), to(std::move(to)), pins(std::move(pins)), max_visited(max_visited),
	width(land.GetWidth()), height(land.GetHeight()), flat_price(std::max(1U, land.GetFlatPrice())), strict(!this->pins.empty())
{
	assert(this->pins.size() <= MAX_PINS);

	uint32_t sum = weights.shortest + weights.fastest + weights.cheapest;
	if (sum == 0) {
		weights = {};
		sum = 3;
	}
	static constexpr uint32_t TO_DIVIDE = WEIGHT_SUM - 3 * MIN_WEIGHT;
	this->weight_short = MIN_WEIGHT + TO_DIVIDE * weights.shortest / sum;
	this->weight_fast = MIN_WEIGHT + TO_DIVIDE * weights.fastest / sum;
	this->weight_cheap = WEIGHT_SUM - this->weight_short - this->weight_fast;

	this->goal_area = {INT_MAX, INT_MAX, INT_MIN, INT_MIN};
	for (const RouteEnd &end : this->to) {
		int x = end.cell % this->width, y = end.cell / this->width;
		this->goal_area = {std::min(this->goal_area.left, x), std::min(this->goal_area.top, y), std::max(this->goal_area.right, x), std::max(this->goal_area.bottom, y)};
	}
	this->Begin();
}

/** Forget everything, and begin at the platforms. */
void RouteSearch::Begin()
{
	uint columns = CeilDiv(this->width, 1U << PAGE_BITS), rows = CeilDiv(this->height, 1U << PAGE_BITS);
	this->pages.clear();
	this->pages.resize(static_cast<size_t>(columns) * rows * (this->pins.size() + 1));
	this->goals.assign(this->to.size(), {});
	this->queue = {};
	if (this->to.empty()) return;
	for (size_t i = 0; i < this->from.size(); i++) this->Examine(START | static_cast<Key>(i), this->GetCost(0, 0, this->from[i].price) + this->from[i].dislike * WEIGHT_SUM);
}

/** Get a node, which is made if needed. */
RouteSearch::Node &RouteSearch::GetNode(Key key)
{
	if ((key & GOAL) != 0) return this->goals[key & ~GOAL];
	uint32_t cell = KeyCell(key);
	uint x = cell % this->width, y = cell / this->width;
	uint columns = CeilDiv(this->width, 1U << PAGE_BITS), rows = CeilDiv(this->height, 1U << PAGE_BITS);
	auto &page = this->pages[(KeyPassed(key) * rows + (y >> PAGE_BITS)) * columns + (x >> PAGE_BITS)];
	if (page == nullptr) page = std::make_unique<Page>();
	static constexpr uint MASK = (1U << PAGE_BITS) - 1;
	return (*page)[(((y & MASK) << PAGE_BITS | (x & MASK)) << 4) | (key & 0xF)];
}

/** Get the area between two tiles. */
RouteSearch::Area RouteSearch::MakeArea(uint32_t a, uint32_t b) const
{
	auto [left, right] = std::minmax<int>({static_cast<int>(a % this->width), static_cast<int>(b % this->width)});
	auto [top, bottom] = std::minmax<int>({static_cast<int>(a / this->width), static_cast<int>(b / this->width)});
	return {left, top, right, bottom};
}

/** Get the tiles of a platform. */
RouteSearch::Area RouteSearch::GetPlatformArea(const RouteEnd &end, bool start) const
{
	Area area = this->MakeArea(end.cell, end.cell);
	TileIndexDiffC diff = TileIndexDiffCByDiagDir(start ? ReverseDiagDir(end.dir) : end.dir);
	int more = end.length - 1;
	area.left += std::min(0, diff.x * more);
	area.right += std::max(0, diff.x * more);
	area.top += std::min(0, diff.y * more);
	area.bottom += std::max(0, diff.y * more);
	return area;
}

/** Get the tile next to another one, or \c UINT32_MAX at the edge of the map. */
uint32_t RouteSearch::Move(uint32_t cell, DiagDirection dir) const
{
	TileIndexDiffC diff = TileIndexDiffCByDiagDir(dir);
	int x = static_cast<int>(cell % this->width) + diff.x, y = static_cast<int>(cell / this->width) + diff.y;
	if (x < 0 || y < 0 || x >= this->width || y >= this->height) return UINT32_MAX;
	return y * this->width + x;
}

/** Get the tiles that are used by what leads to a node. */
RouteSearch::Area RouteSearch::GetNodeArea(Key key)
{
	if ((key & START) != 0) return this->GetPlatformArea(this->from[key & ~START], true);
	uint32_t cell = KeyCell(key);
	const Node &node = this->GetNode(key);
	if (node.kind == RoutePieceKind::Track) return this->MakeArea(cell, cell);

	DiagDirection dir = TrackdirToExitdir(KeyTrackdir(key));
	uint32_t before = (node.parent & START) != 0 ? this->from[node.parent & ~START].cell : KeyCell(node.parent);
	return this->MakeArea(this->Move(before, dir), cell);
}

/** Whether the way to a node uses some tiles already. */
bool RouteSearch::IsUsedBefore(Key key, const Area &area)
{
	while (true) {
		if (this->GetNodeArea(key).Overlaps(area)) return true;
		if ((key & START) != 0) return false;
		key = this->GetNode(key).parent;
	}
}

/** Convert a price to something that can be compared with a length. */
uint32_t RouteSearch::GetPriceMeasure(uint32_t price) const
{
	return static_cast<uint32_t>(std::min<uint64_t>(static_cast<uint64_t>(price) * STRAIGHT / this->flat_price, MAX_PRICE_MEASURE));
}

/** Combine everything that matters. */
uint32_t RouteSearch::GetCost(uint32_t length, uint32_t time, uint32_t price) const
{
	return length * this->weight_short + time * this->weight_fast + this->GetPriceMeasure(price) * this->weight_cheap;
}

/** Get the cost of using something that is there already. */
uint32_t RouteSearch::GetReuseCost(uint32_t length, uint32_t time) const
{
	/* It has no price, but counts like new track: otherwise detours would cost nothing for those who want it cheap. */
	uint64_t cost = static_cast<uint64_t>(length) * this->weight_short + static_cast<uint64_t>(time) * this->weight_fast + CeilDiv(length, STRAIGHT) * STRAIGHT * this->weight_cheap;
	return static_cast<uint32_t>(cost * this->land.GetReusePercent() / 100);
}

/** Get the lowest possible cost of the rest of the way. */
uint32_t RouteSearch::Estimate(uint32_t cell, size_t passed) const
{
	uint32_t length = 0, pieces = 0;
	auto add = [&](uint dx, uint dy) {
		uint32_t both = std::min(dx, dy), one = std::max(dx, dy) - both;
		/* The piece at the end does not always count completely. */
		length += std::max(both * 2 * HALF + one * STRAIGHT, STRAIGHT) - STRAIGHT;
		pieces += std::max(dx + dy, 1U) - 1;
	};
	int x = cell % this->width, y = cell / this->width;
	for (size_t i = passed; i < this->pins.size(); i++) {
		int px = this->pins[i] % this->width, py = this->pins[i] / this->width;
		add(abs(px - x), abs(py - y));
		x = px;
		y = py;
	}
	add(std::max({0, this->goal_area.left - x, x - this->goal_area.right}), std::max({0, this->goal_area.top - y, y - this->goal_area.bottom}));
	uint64_t cost = length * (this->weight_short + this->weight_fast) + pieces * STRAIGHT * this->weight_cheap;
	return static_cast<uint32_t>(cost * this->land.GetReusePercent() / 100);
}

/** Get the time for a piece of track after something else. */
uint32_t RouteSearch::GetTrackTime(Key parent, uint32_t cell, Trackdir td)
{
	Trackdir before = (parent & START) != 0 ? DiagDirToDiagTrackdir(this->from[parent & ~START].dir) : KeyTrackdir(parent);
	uint32_t time = IsDiagonalTrackdir(td) ? STRAIGHT : HALF;
	if (TrackdirToDirection(before) != TrackdirToDirection(td)) time += TIME_CURVE;
	if (this->land.GetEdgeHeight(cell, TrackdirToExitdir(td)) > this->land.GetEdgeHeight(cell, TrackdirToExitdir(ReverseTrackdir(td)))) time += TIME_CLIMB;
	return time;
}

/**
 * Remember a way to a place, if it is the best one so far.
 * @param parent Where it comes from.
 * @param cost Cost until there.
 * @param kind What is built.
 * @param first First tile of what is built.
 * @param cell Last tile of what is built.
 * @param td Direction at the end.
 * @param step Cost of what is built.
 */
void RouteSearch::Reach(Key parent, uint32_t cost, RoutePieceKind kind, uint32_t first, uint32_t cell, Trackdir td, uint32_t step)
{
	size_t passed = (parent & START) != 0 ? 0 : KeyPassed(parent);
	if (passed < this->pins.size()) {
		Area area = this->MakeArea(first, cell);
		while (passed < this->pins.size() && area.Overlaps(this->MakeArea(this->pins[passed], this->pins[passed]))) passed++;
	}

	Key key = this->MakeKey(passed, cell, td);
	Node &node = this->GetNode(key);
	cost += step;
	if (cost >= node.cost) return;
	node = {cost, parent, kind};
	this->queue.push({cost + this->Estimate(cell, passed), cost, key});
}

/** Look where to go from a node. */
void RouteSearch::Examine(Key key, uint32_t cost)
{
	bool start = (key & START) != 0;
	uint32_t cell = start ? this->from[key & ~START].cell : KeyCell(key);
	Trackdir td = start ? DiagDirToDiagTrackdir(this->from[key & ~START].dir) : KeyTrackdir(key);
	DiagDirection dir = TrackdirToExitdir(td);
	uint32_t next = this->Move(cell, dir);
	if (next == UINT32_MAX) return;

	size_t passed = start ? 0 : KeyPassed(key);
	if (passed == this->pins.size()) {
		for (size_t i = 0; i < this->to.size(); i++) {
			const RouteEnd &end = this->to[i];
			if (end.cell != next || end.dir != dir) continue;
			if (this->strict && this->IsUsedBefore(key, this->GetPlatformArea(end, false))) continue;
			uint32_t total = cost + this->GetCost(0, 0, end.price) + end.dislike * WEIGHT_SUM;
			if (total >= this->goals[i].cost) continue;
			this->goals[i] = {total, key, RoutePieceKind::Track};
			this->queue.push({total, total, GOAL | static_cast<Key>(i)});
		}
	}

	if (this->strict && this->IsUsedBefore(key, this->MakeArea(next, next))) return;

	TrackdirBits trackdirs = TrackdirReachesTrackdirs(td);
	trackdirs.Reset(TrackdirCrossesTrackdirs(td));
	for (Trackdir to : trackdirs) {
		if (!IsValidTrackdir(to)) continue;
		if (this->land.CanReuse(next, to)) {
			this->Reach(key, cost, RoutePieceKind::Track, next, next, to, this->GetReuseCost(IsDiagonalTrackdir(to) ? STRAIGHT : HALF, this->GetTrackTime(key, next, to)));
			continue;
		}
		auto price = this->land.GetTrackPrice(next, TrackdirToTrack(to));
		if (!price.has_value()) continue;
		uint32_t length = IsDiagonalTrackdir(to) ? STRAIGHT : HALF;
		this->Reach(key, cost, RoutePieceKind::Track, next, next, to, this->GetCost(length, this->GetTrackTime(key, next, to), *price) + this->land.GetDislike(next) * WEIGHT_SUM);
	}

	/* Bridges and tunnels are in line with the track before them, or after a curve. */
	Trackdir straight = DiagDirToDiagTrackdir(dir);
	auto add_span = [&](RoutePieceKind kind, const RouteSpan &span, bool reused = false) {
		Area area = this->MakeArea(next, span.end);
		if (this->strict && this->IsUsedBefore(key, area)) return;
		uint32_t length = (area.right - area.left + area.bottom - area.top + 1) * STRAIGHT;
		uint32_t time = length * span.slowness / 100;
		if (TrackdirToDirection(td) != TrackdirToDirection(straight)) time += TIME_CURVE;
		this->Reach(key, cost, kind, next, span.end, straight, reused ? this->GetReuseCost(length, time) : this->GetCost(length, time, span.price));
	};
	if (auto span = this->land.GetReusedSpan(next, dir); span.has_value()) {
		add_span(span->kind, *span, true);
		return;
	}
	for (const RouteSpan &span : this->land.GetBridges(next, dir)) add_span(RoutePieceKind::Bridge, span);
	if (auto tunnel = this->land.GetTunnel(next, dir); tunnel.has_value()) add_span(RoutePieceKind::Tunnel, *tunnel);
}

/**
 * Collect the result.
 * @param goal The platform that was reached.
 * @return Whether it can be used; not if the line crosses itself.
 */
bool RouteSearch::Finish(Key goal)
{
	std::vector<Area> areas{this->GetPlatformArea(this->to[goal & ~GOAL], false)};
	this->result = {};
	this->result.to = goal & ~GOAL;
	this->result.cost = this->goals[this->result.to].cost;
	this->result.price = this->to[this->result.to].price;

	Key key = this->goals[this->result.to].parent;
	for (;; key = this->GetNode(key).parent) {
		Area area = this->GetNodeArea(key);
		if (std::ranges::any_of(areas, [&](const Area &other) { return other.Overlaps(area); })) return false;
		areas.push_back(area);
		if ((key & START) != 0) break;

		const Node &node = this->GetNode(key);
		RoutePiece piece;
		piece.kind = node.kind;
		piece.trackdir = KeyTrackdir(key);
		piece.end = KeyCell(key);
		uint32_t before = (node.parent & START) != 0 ? this->from[node.parent & ~START].cell : KeyCell(node.parent);
		Trackdir td_before = (node.parent & START) != 0 ? DiagDirToDiagTrackdir(this->from[node.parent & ~START].dir) : KeyTrackdir(node.parent);
		DiagDirection dir = TrackdirToExitdir(td_before);
		piece.cell = this->Move(before, dir);

		uint32_t length, time;
		if (piece.kind == RoutePieceKind::Track) {
			length = IsDiagonalTrackdir(piece.trackdir) ? STRAIGHT : HALF;
			time = this->GetTrackTime(node.parent, piece.cell, piece.trackdir);
			piece.reused = this->land.CanReuse(piece.cell, piece.trackdir);
			if (!piece.reused) piece.price = this->land.GetTrackPrice(piece.cell, TrackdirToTrack(piece.trackdir)).value_or(0);
			piece.climb = Clamp(this->land.GetEdgeHeight(piece.cell, TrackdirToExitdir(piece.trackdir)) - this->land.GetEdgeHeight(piece.cell, TrackdirToExitdir(ReverseTrackdir(piece.trackdir))), -1, 1);
		} else {
			RouteSpan span{};
			if (auto old = this->land.GetReusedSpan(piece.cell, dir); old.has_value()) {
				span = *old;
				piece.reused = true;
			} else if (piece.kind == RoutePieceKind::Tunnel) {
				span = this->land.GetTunnel(piece.cell, dir).value_or(RouteSpan{});
			} else {
				for (const RouteSpan &bridge : this->land.GetBridges(piece.cell, dir)) {
					if (bridge.end == piece.end) span = bridge;
				}
			}
			length = (area.right - area.left + area.bottom - area.top + 1) * STRAIGHT;
			time = length * span.slowness / 100;
			if (TrackdirToDirection(td_before) != TrackdirToDirection(piece.trackdir)) time += TIME_CURVE;
			piece.price = piece.reused ? 0 : span.price;
		}
		this->result.length += length;
		this->result.time += time;
		this->result.price += piece.price;
		this->result.pieces.push_back(piece);
	}
	this->result.from = key & ~START;
	this->result.price += this->from[this->result.from].price;
	std::ranges::reverse(this->result.pieces);
	return true;
}

/**
 * Continue the search.
 * @param nodes How many places to examine at most.
 * @return How far it is. Don't continue unless it is RouteStatus::Searching.
 */
RouteStatus RouteSearch::Step(uint nodes)
{
	for (; nodes > 0; nodes--) {
		if (this->queue.empty()) return RouteStatus::NoWay;
		Entry entry = this->queue.top();
		this->queue.pop();
		if (entry.cost != this->GetNode(entry.key).cost) continue; // There is a better way by now.

		if ((entry.key & GOAL) != 0) {
			if (this->Finish(entry.key)) return RouteStatus::Found;
			if (this->strict) continue;
			/* Only happens in odd cases, like leaving in the wrong direction. Checking it all the time is slower. */
			this->strict = true;
			this->Begin();
			continue;
		}
		if (this->visited >= this->max_visited) return RouteStatus::TooFar;
		this->visited++;
		this->Examine(entry.key, entry.cost);
	}
	return RouteStatus::Searching;
}
