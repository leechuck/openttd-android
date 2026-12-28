/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

/** @file train_estimate.cpp Tests for the estimates of what a train can do. */

#include "../stdafx.h"

#include "../3rdparty/catch2/catch.hpp"

#include "../train_estimate.h"

#include "../safeguards.h"

/** Steam engine with seven coal trucks, about as in the original game. */
static constexpr TrainFigures COAL_TRAIN{176, 140, 1000, 141000, 112, 40, 64, false};

static std::vector<RouteStep> Flat(size_t tiles)
{
	return std::vector<RouteStep>(tiles);
}

TEST_CASE("TrainEstimate - flat track")
{
	auto ticks = GetTravelTicks(COAL_TRAIN, Flat(200), false, 3);
	REQUIRE(ticks.has_value());
	/* Twice per tick a train makes 3/4 of its speed as progress, and needs 192 for 1/16 of a tile. */
	double ideal = 200.0 * 16 * 192 / (2 * 112 * 3 / 4);
	CHECK(*ticks >= ideal);
	CHECK(*ticks < ideal * 1.1);

	auto limited = Flat(200);
	for (RouteStep &step : limited) step.max_speed = 56;
	CHECK(*GetTravelTicks(COAL_TRAIN, limited, false, 3) > *ticks * 19 / 10);
}

TEST_CASE("TrainEstimate - weight and slopes")
{
	auto hills = Flat(100);
	for (size_t i = 20; i < 100; i += 10) hills[i].climb = i % 20 == 0 ? 1 : -1;

	auto empty = GetTravelTicks(COAL_TRAIN, hills, false, 3), full = GetTravelTicks(COAL_TRAIN, hills, true, 3);
	REQUIRE(empty.has_value());
	REQUIRE(full.has_value());
	CHECK(*full >= *empty);
	CHECK(*full >= *GetTravelTicks(COAL_TRAIN, Flat(100), true, 3));

	std::optional<uint32_t> last;
	for (uint32_t weight : {50, 200, 400, 800}) {
		TrainFigures train = COAL_TRAIN;
		train.weight_empty = weight;
		auto ticks = GetTravelTicks(train, Flat(100), false, 3);
		REQUIRE(ticks.has_value());
		if (last.has_value()) CHECK(*ticks >= *last);
		last = ticks;
	}
}

TEST_CASE("TrainEstimate - too weak for the slope")
{
	auto hill = Flat(40);
	for (size_t i = 20; i < 30; i++) hill[i].climb = 1;
	TrainFigures train = COAL_TRAIN;
	train.power = 600;
	train.weight_cargo = 1500;
	CHECK(GetTravelTicks(train, hill, false, 5).has_value());
	CHECK_FALSE(GetTravelTicks(train, hill, true, 5).has_value());

	CHECK_FALSE(GetTravelTicks({}, hill, false, 5).has_value());
	CHECK(GetTravelTicks(COAL_TRAIN, {}, false, 5) == 0);
}

TEST_CASE("TrainEstimate - cargo that is left")
{
	CHECK(GetFreeCargo(100, 0, 60, 0) == 60);
	CHECK(GetFreeCargo(100, 60, 60, 0) == 0);
	CHECK(GetFreeCargo(100, 90, 60, 0) == 0);
	CHECK(GetFreeCargo(100, 0, 60, 40) == 30);
	CHECK(GetFreeCargo(100, 0, 60, 1000) == 0);
	CHECK(GetFreeCargo(0, 0, 60, 0) == 0);
}

TEST_CASE("TrainEstimate - rating by how often a train comes")
{
	/* Always a train there. */
	CHECK(GetServiceRating(0, 1000, 85) == (130 + 63) * 100 / 255);
	/* The longer it is away, the worse. */
	uint last = 100;
	for (uint32_t away : {500, 1000, 2000, 4000, 8000}) {
		uint rating = GetServiceRating(away, away + 500, 120);
		CHECK(rating < last);
		last = rating;
	}
	CHECK(last >= 25);
	/* Fast trains are liked. */
	CHECK(GetServiceRating(2000, 2500, 200) > GetServiceRating(2000, 2500, 100));
	CHECK(GetServiceRating(0, 0, 0) > 0);
}

TEST_CASE("TrainEstimate - trips")
{
	TripFigures figures{2000, 500, 27010, 140, 100000, 0, false};
	TripResult busy = GetTrips(figures);
	CHECK(busy.trips_x16 == 27010 * 16 / 2500);
	CHECK(busy.load_there == 140);
	CHECK(busy.load_back == 0);

	for (bool full_load : {false, true}) {
		for (uint cargo : {0, 1, 139, 500, 1400, 5000}) {
			CAPTURE(full_load, cargo);
			figures.full_load = full_load;
			figures.cargo_there = figures.cargo_back = cargo;
			TripResult result = GetTrips(figures);
			CHECK(result.trips_x16 <= busy.trips_x16);
			CHECK(result.load_there <= 140);
			CHECK(result.load_back <= 140);
			CHECK(result.load_there * result.trips_x16 <= cargo * 16);
			CHECK(result.load_back * result.trips_x16 <= cargo * 16);
			if (full_load && result.trips_x16 > 0) CHECK(result.load_there == 140);
		}
	}
	CHECK(GetTrips({}).trips_x16 == 0);
}
