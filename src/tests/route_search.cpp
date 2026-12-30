/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

/** @file route_search.cpp Tests for finding the way of a new railway line. */

#include "../stdafx.h"

#include "../3rdparty/catch2/catch.hpp"

#include "../route_search.h"
#include "../track_func.h"

#include "../safeguards.h"

/** Land that is made up. */
class TestLand : public RouteLand {
public:
	enum Kind : uint8_t { Empty, Water, Wall };

	uint width, height;
	std::vector<Kind> kinds;
	std::vector<int> corners;

	TestLand(uint width, uint height) : width(width), height(height), kinds(width * height), corners((width + 1) * (height + 1)) {}

	uint32_t Cell(uint x, uint y) const { return y * this->width + x; }
	int &Corner(uint x, uint y) { return this->corners[y * (this->width + 1) + x]; }

	void Fill(uint left, uint top, uint right, uint bottom, Kind kind)
	{
		for (uint y = top; y <= bottom; y++) {
			for (uint x = left; x <= right; x++) this->kinds[this->Cell(x, y)] = kind;
		}
	}

	uint GetWidth() const override { return this->width; }
	uint GetHeight() const override { return this->height; }
	uint32_t GetFlatPrice() const override { return 100; }

	int GetEdgeHeight(uint32_t cell, DiagDirection side) override
	{
		uint x = cell % this->width, y = cell / this->width;
		switch (side) {
			case DiagDirection::NE: return std::max(this->Corner(x, y), this->Corner(x, y + 1));
			case DiagDirection::SE: return std::max(this->Corner(x, y + 1), this->Corner(x + 1, y + 1));
			case DiagDirection::SW: return std::max(this->Corner(x + 1, y), this->Corner(x + 1, y + 1));
			case DiagDirection::NW: return std::max(this->Corner(x, y), this->Corner(x + 1, y));
			default: NOT_REACHED();
		}
	}

	std::set<uint32_t> taken; ///< Tiles of another track.
	std::set<uint32_t> beside; ///< Tiles near it.

	uint32_t GetDislike(uint32_t cell) override { return this->beside.empty() || this->beside.contains(cell) ? 0 : 15; }

	/** Keep away from a track, but stay near it. */
	void Take(const RouteResult &result)
	{
		for (const RoutePiece &piece : result.pieces) {
			this->taken.insert(piece.cell);
			int x = piece.cell % this->width, y = piece.cell / this->width;
			for (int dy = -2; dy <= 2; dy++) {
				for (int dx = -2; dx <= 2; dx++) this->beside.insert(this->Cell(Clamp<int>(x + dx, 0, this->width - 1), Clamp<int>(y + dy, 0, this->height - 1)));
			}
		}
	}

	std::optional<uint32_t> GetTrackPrice(uint32_t cell, Track track) override
	{
		if (this->taken.contains(cell)) return std::nullopt;
		if (this->kinds[cell] != Empty) return std::nullopt;
		Trackdir td = TrackToTrackdir(track);
		int climb = this->GetEdgeHeight(cell, TrackdirToExitdir(td)) - this->GetEdgeHeight(cell, TrackdirToExitdir(ReverseTrackdir(td)));
		if (abs(climb) > (IsDiagonalTrack(track) ? 1 : 0)) return std::nullopt;
		return climb == 0 ? 100 : 200;
	}

	/** Get the next tile, if there is one. */
	std::optional<uint32_t> Next(uint32_t cell, DiagDirection dir) const
	{
		static constexpr std::pair<int, int> OFFSET[] = {{-1, 0}, {0, 1}, {1, 0}, {0, -1}};
		int x = cell % this->width + OFFSET[to_underlying(dir)].first, y = cell / this->width + OFFSET[to_underlying(dir)].second;
		if (x < 0 || y < 0 || x >= static_cast<int>(this->width) || y >= static_cast<int>(this->height)) return std::nullopt;
		return this->Cell(x, y);
	}

	std::vector<RouteSpan> bridges;

	std::span<const RouteSpan> GetBridges(uint32_t cell, DiagDirection dir) override
	{
		this->bridges.clear();
		if (this->kinds[cell] != Empty) return {};
		int level = this->GetEdgeHeight(cell, ReverseDiagDir(dir));
		uint32_t length = 1;
		for (auto cur = this->Next(cell, dir); cur.has_value() && length < 20 && this->bridges.empty(); cur = this->Next(*cur, dir)) {
			if (this->kinds[*cur] == Wall || this->GetEdgeHeight(*cur, dir) > level) break;
			length++;
			if (length == 2 && this->kinds[*cur] == Empty) break;
			if (this->kinds[*cur] == Empty && this->GetEdgeHeight(*cur, dir) == level) this->bridges.push_back({*cur, 1000 * length, 100});
		}
		return this->bridges;
	}

	std::optional<RouteSpan> GetTunnel(uint32_t cell, DiagDirection dir) override
	{
		if (this->kinds[cell] != Empty) return std::nullopt;
		int level = this->GetEdgeHeight(cell, ReverseDiagDir(dir));
		if (this->GetEdgeHeight(cell, dir) != level + 1) return std::nullopt;
		uint32_t length = 1;
		for (auto cur = this->Next(cell, dir); cur.has_value(); cur = this->Next(*cur, dir)) {
			length++;
			if (this->GetEdgeHeight(*cur, dir) != level) continue;
			if (this->kinds[*cur] != Empty) return std::nullopt;
			return RouteSpan{*cur, 2000 * length, 100};
		}
		return std::nullopt;
	}
};

static RouteStatus Run(RouteSearch &search)
{
	RouteStatus status;
	do {
		status = search.Step(1000);
	} while (status == RouteStatus::Searching);
	return status;
}

/** Check that a train can go along the way, and that nothing is used twice. */
static void CheckWay(TestLand &land, const RouteResult &result, const RouteEnd &from, const RouteEnd &to)
{
	std::set<uint32_t> used{from.cell, to.cell};
	uint32_t last = from.cell;
	Trackdir last_td = DiagDirToDiagTrackdir(from.dir);
	for (const RoutePiece &piece : result.pieces) {
		REQUIRE(land.Next(last, TrackdirToExitdir(last_td)) == piece.cell);
		REQUIRE(TrackdirReachesTrackdirs(last_td).Test(piece.trackdir));
		REQUIRE_FALSE(TrackdirCrossesTrackdirs(last_td).Test(piece.trackdir));
		REQUIRE(used.insert(piece.cell).second);
		REQUIRE((piece.kind == RoutePieceKind::Track) == (piece.cell == piece.end));
		for (uint32_t cell = piece.cell; cell != piece.end;) {
			cell = *land.Next(cell, TrackdirToExitdir(piece.trackdir));
			REQUIRE(used.insert(cell).second);
		}
		last = piece.end;
		last_td = piece.trackdir;
	}
	REQUIRE(land.Next(last, TrackdirToExitdir(last_td)) == to.cell);
	REQUIRE(TrackdirToExitdir(last_td) == to.dir);
}

/** Search between two platforms. */
static RouteResult Find(TestLand &land, RouteWeights weights, RouteEnd from, RouteEnd to, std::vector<uint32_t> pins = {})
{
	RouteSearch search(land, weights, {from}, {to}, pins);
	REQUIRE(Run(search) == RouteStatus::Found);
	CheckWay(land, search.GetResult(), from, to);
	return search.GetResult();
}

static size_t CountKind(const RouteResult &result, RoutePieceKind kind)
{
	return std::ranges::count(result.pieces, kind, &RoutePiece::kind);
}

TEST_CASE("RouteSearch - straight line")
{
	TestLand land(64, 64);
	auto result = Find(land, {1, 1, 1}, {land.Cell(10, 20), DiagDirection::SW, 500}, {land.Cell(40, 20), DiagDirection::SW, 700});
	CHECK(result.pieces.size() == 29);
	CHECK(result.length == 2900);
	CHECK(result.time == 2900);
	CHECK(result.price == 2900 + 500 + 700);
}

TEST_CASE("RouteSearch - next to each other")
{
	TestLand land(64, 64);
	CHECK(Find(land, {1, 1, 1}, {land.Cell(10, 20), DiagDirection::SW}, {land.Cell(11, 20), DiagDirection::SW}).pieces.empty());
}

TEST_CASE("RouteSearch - around a wall")
{
	TestLand land(64, 64);
	land.Fill(25, 10, 25, 63, TestLand::Wall);
	auto result = Find(land, {1, 1, 1}, {land.Cell(10, 20), DiagDirection::SW}, {land.Cell(40, 20), DiagDirection::SW});
	CHECK(result.length > 2900);

	land.Fill(25, 0, 25, 63, TestLand::Wall);
	RouteSearch search(land, {1, 1, 1}, {{land.Cell(10, 20), DiagDirection::SW}}, {{land.Cell(40, 20), DiagDirection::SW}});
	CHECK(Run(search) == RouteStatus::NoWay);
}

TEST_CASE("RouteSearch - turning around")
{
	TestLand land(64, 64);
	/* Leaves in the wrong direction, so it has to go around the own platform. */
	RouteEnd from{land.Cell(30, 20), DiagDirection::NE, 0, 5}, to{land.Cell(50, 20), DiagDirection::SW, 0, 5};
	auto result = Find(land, {1, 1, 1}, from, to);
	for (const RoutePiece &piece : result.pieces) {
		uint x = piece.cell % 64, y = piece.cell / 64;
		CHECK_FALSE((y == 20 && x >= 30 && x < 35));
	}
}

TEST_CASE("RouteSearch - river")
{
	TestLand land(64, 64);
	land.Fill(25, 8, 27, 63, TestLand::Water);
	RouteEnd from{land.Cell(10, 20), DiagDirection::SW}, to{land.Cell(40, 20), DiagDirection::SW};
	CHECK(CountKind(Find(land, {1, 0, 0}, from, to), RoutePieceKind::Bridge) == 1);
	CHECK(CountKind(Find(land, {0, 0, 1}, from, to), RoutePieceKind::Bridge) == 0);
}

TEST_CASE("RouteSearch - ridge")
{
	TestLand land(64, 64);
	for (uint y = 0; y <= 64; y++) {
		for (uint x = 20; x <= 30; x++) land.Corner(x, y) = std::min({x - 19, 31 - x, 3U});
	}
	RouteEnd from{land.Cell(10, 20), DiagDirection::SW}, to{land.Cell(40, 20), DiagDirection::SW};
	auto over = Find(land, {0, 0, 1}, from, to);
	CHECK(CountKind(over, RoutePieceKind::Tunnel) == 0);
	CHECK(std::ranges::count(over.pieces, 1, &RoutePiece::climb) == 3);
	CHECK(std::ranges::count(over.pieces, -1, &RoutePiece::climb) == 3);
	CHECK(CountKind(Find(land, {0, 1, 0}, from, to), RoutePieceKind::Tunnel) == 1);
}

/** Make hills and lakes. */
static TestLand MakeHills(uint size, uint32_t seed)
{
	TestLand land(size, size);
	std::mt19937 random(seed);
	for (uint i = 0; i < size * size / 300; i++) {
		int cx = random() % size, cy = random() % size, h = random() % 6 + 1;
		for (int y = std::max(0, cy - h); y <= std::min<int>(size, cy + h); y++) {
			for (int x = std::max(0, cx - h); x <= std::min<int>(size, cx + h); x++) {
				land.Corner(x, y) = std::max(land.Corner(x, y), h - std::max(abs(x - cx), abs(y - cy)));
			}
		}
	}
	for (uint i = 0; i < size * size / 400; i++) {
		uint x = random() % (size - 6), y = random() % (size - 6);
		land.Fill(x, y, x + random() % 5, y + random() % 5, random() % 3 == 0 ? TestLand::Wall : TestLand::Water);
	}
	return land;
}

TEST_CASE("RouteSearch - each bar is best at its own")
{
	uint found = 0;
	for (uint32_t seed = 0; seed < 20; seed++) {
		TestLand land = MakeHills(96, seed);
		RouteEnd from{land.Cell(10, 12), DiagDirection::SW}, to{land.Cell(84, 70), DiagDirection::SW};
		RouteSearch search(land, {1, 1, 1}, {from}, {to});
		if (Run(search) != RouteStatus::Found) continue;
		found++;

		auto shortest = Find(land, {100, 0, 0}, from, to), fastest = Find(land, {0, 100, 0}, from, to), cheapest = Find(land, {0, 0, 100}, from, to);
		CHECK(shortest.length * 100 <= std::min(fastest.length, cheapest.length) * 103);
		CHECK(fastest.time * 100 <= std::min(shortest.time, cheapest.time) * 103);
		CHECK(cheapest.price * 100 <= std::min(shortest.price, fastest.price) * 103);
	}
	CHECK(found >= 15);
}

TEST_CASE("RouteSearch - pins")
{
	TestLand land(64, 64);
	RouteEnd from{land.Cell(10, 20), DiagDirection::SW, 0, 3}, to{land.Cell(40, 20), DiagDirection::SW, 0, 3};
	/* The last one needs a way back that does not cross the way there. */
	for (std::vector<uint32_t> pins : std::vector<std::vector<uint32_t>>{{land.Cell(25, 40)}, {land.Cell(20, 10), land.Cell(30, 35)}, {land.Cell(35, 35), land.Cell(20, 45), land.Cell(5, 5)}}) {
		auto result = Find(land, {1, 1, 1}, from, to, pins);
		auto it = result.pieces.begin();
		for (uint32_t pin : pins) {
			it = std::ranges::find(it, result.pieces.end(), pin, &RoutePiece::cell);
			REQUIRE(it != result.pieces.end());
		}
	}
}

TEST_CASE("RouteSearch - chooses among platforms")
{
	TestLand land(64, 64);
	std::vector<RouteEnd> from{{land.Cell(5, 20), DiagDirection::SW}, {land.Cell(12, 20), DiagDirection::SW}, {land.Cell(14, 20), DiagDirection::SW, 5000}};
	std::vector<RouteEnd> to{{land.Cell(50, 20), DiagDirection::SW}, {land.Cell(40, 20), DiagDirection::SW}};
	RouteSearch search(land, {1, 1, 1}, from, to);
	REQUIRE(Run(search) == RouteStatus::Found);
	CHECK(search.GetResult().from == 1);
	CHECK(search.GetResult().to == 1);
}

/** Find a second track in the other direction. */
static RouteResult FindBack(TestLand &land, const RouteResult &there, RouteEnd from, RouteEnd to, RouteWeights weights = {1, 1, 1})
{
	land.Take(there);
	auto back = Find(land, weights, from, to);
	for (const RoutePiece &piece : back.pieces) CHECK_FALSE(land.taken.contains(piece.cell));
	return back;
}

static size_t CountApart(TestLand &land, const RouteResult &result)
{
	return std::ranges::count_if(result.pieces, [&](const RoutePiece &piece) { return !land.beside.contains(piece.cell); });
}

TEST_CASE("RouteSearch - two tracks beside each other")
{
	TestLand land(96, 96);
	/* Leave room at both ends, as the planner does. */
	land.taken = {land.Cell(79, 59), land.Cell(78, 59), land.Cell(11, 19), land.Cell(12, 19)};
	auto there = Find(land, {1, 1, 1}, {land.Cell(10, 20), DiagDirection::SW}, {land.Cell(80, 60), DiagDirection::SW});
	land.taken.clear();
	auto back = FindBack(land, there, {land.Cell(80, 59), DiagDirection::NE}, {land.Cell(10, 19), DiagDirection::NE});
	CHECK(back.length <= there.length + 200);
	CHECK(CountApart(land, back) == 0);
}

TEST_CASE("RouteSearch - two tracks part where that is better")
{
	TestLand land(96, 96);
	/* Two gaps, each with room for one track only. */
	land.Fill(40, 0, 42, 95, TestLand::Wall);
	land.Fill(40, 20, 42, 20, TestLand::Empty);
	land.Fill(40, 34, 42, 34, TestLand::Empty);
	auto there = Find(land, {1, 1, 1}, {land.Cell(10, 20), DiagDirection::SW}, {land.Cell(80, 20), DiagDirection::SW});
	auto back = FindBack(land, there, {land.Cell(80, 21), DiagDirection::NE}, {land.Cell(10, 21), DiagDirection::NE});
	CHECK(CountApart(land, back) > 0);
	CHECK(back.length > there.length);
}

TEST_CASE("RouteSearch - too far")
{
	TestLand land(256, 256);
	land.Fill(128, 0, 128, 255, TestLand::Wall);
	RouteSearch search(land, {1, 1, 1}, {{land.Cell(10, 10), DiagDirection::SW}}, {{land.Cell(240, 240), DiagDirection::SW}}, {}, 5000);
	CHECK(Run(search) == RouteStatus::TooFar);
	CHECK(search.GetVisited() <= 5001);
}
