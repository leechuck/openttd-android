/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

/** @file train_estimate.cpp Estimates of what a train can do: travel time, cargo and number of trips. */

#include "stdafx.h"
#include "core/math_func.hpp"
#include "train_estimate.h"

#include "safeguards.h"

static constexpr int STEP_DISTANCE = 192; ///< Progress needed for 1/16 of a tile, see TILE_AXIAL_DISTANCE.
static constexpr int CRAWL_SPEED = 10; ///< Below this speed a train is in trouble.
static constexpr uint MAX_CRAWL = 600; ///< How long a train may take to get faster than #CRAWL_SPEED.

/**
 * Estimate how long a train takes from standing still at the start of a route to passing its end.
 * This does the same as GroundVehicle::GetAcceleration and Train::UpdateSpeed, without a train.
 * @param train The train.
 * @param route The way.
 * @param full Whether it is loaded.
 * @param slope_steepness Steepness of slopes in percent.
 * @return The time in ticks, or \c std::nullopt when the train (almost) stops on the way.
 */
std::optional<uint32_t> GetTravelTicks(const TrainFigures &train, std::span<const RouteStep> route, bool full, uint8_t slope_steepness)
{
	if (route.empty()) return 0;
	if (train.power == 0 || train.max_speed == 0) return std::nullopt;

	const int64_t mass = std::max<int64_t>(1, train.weight_empty + (full ? train.weight_cargo : 0));
	const int64_t watt = train.power * 746LL;
	const int64_t length = std::max<int64_t>(16, train.length);

	int64_t speed = 0, subspeed = 0;
	int64_t progress = 0; // Within the current step.
	uint64_t calls = 0; // The speed is updated twice per tick.
	uint crawling = 0;

	size_t tail = 0; // The piece where the end of the train is.
	int64_t head_pos = 0, tail_pos = 0; // Start of the pieces, in 1/16 of a tile.
	int64_t climbing = 0; // Sum of climb times length for all pieces from the tail up to the current one.

	for (const RouteStep &step : route) {
		climbing += step.climb * step.length;
		while (tail_pos + route[tail].length + length <= head_pos) {
			climbing -= route[tail].climb * route[tail].length;
			tail_pos += route[tail].length;
			tail++;
		}
		head_pos += step.length;

		const int64_t slope = mass * Clamp<int64_t>(climbing, -length, length) * slope_steepness * 100 / length;
		const int64_t limit = step.max_speed == 0 ? train.max_speed : std::min(train.max_speed, step.max_speed);
		const int64_t distance = step.length * STEP_DISTANCE;

		while (progress < distance) {
			int64_t resistance = slope + 14 * train.air_drag * speed * speed / 1000;
			if (!train.maglev) resistance += 10 * mass + mass * (15 * (512 + speed) / 512);

			int64_t force;
			if (speed == 0) {
				force = train.maglev ? watt : std::min<int64_t>(train.max_te, watt);
				force = std::max(force, mass * 8 + resistance);
			} else if (train.maglev) {
				force = watt / 25;
			} else {
				force = std::min<int64_t>(watt * 18 / (speed * 5), train.max_te);
			}

			int64_t acceleration = 0;
			if (force != resistance) {
				acceleration = (force - resistance) / (mass * 4);
				acceleration = force < resistance ? std::min<int64_t>(-1, acceleration) : std::max<int64_t>(1, acceleration);
			}

			if (speed >= limit && acceleration >= 0) {
				/* Nothing changes until the end of this piece. */
				speed = limit;
				subspeed = 0;
				int64_t advance = std::max<int64_t>(1, speed * 3 / 4);
				int64_t count = CeilDiv(static_cast<uint>(distance - progress), static_cast<uint>(advance));
				calls += count;
				progress += count * advance;
				crawling = 0;
				break;
			}

			subspeed += acceleration;
			speed += subspeed >> 8;
			subspeed &= 0xFF;
			speed = Clamp<int64_t>(speed, 2, limit);
			progress += std::max<int64_t>(1, speed * 3 / 4);
			calls++;

			crawling = speed < std::min<int64_t>(CRAWL_SPEED, limit) ? crawling + 1 : 0;
			if (crawling > MAX_CRAWL) return std::nullopt;
		}
		progress -= distance;
	}
	return static_cast<uint32_t>(calls / 2);
}

/**
 * Estimate what an additional train could get.
 * @param production Production per month.
 * @param transported What is transported already.
 * @param rating_percent The rating a station with good service gets.
 * @param room_of_others Unused room on other trains for the same cargo; three quarters of it are counted, as they do not get everything.
 * @return Amount per month.
 */
uint GetFreeCargo(uint production, uint transported, uint rating_percent, uint room_of_others)
{
	uint possible = static_cast<uint>(static_cast<uint64_t>(production) * rating_percent / 100);
	uint64_t taken = static_cast<uint64_t>(transported) + static_cast<uint64_t>(room_of_others) * 3 / 4;
	return possible > taken ? static_cast<uint>(possible - taken) : 0;
}

/**
 * Estimate how often a train goes, and with how much cargo.
 * @param figures All that matters for it.
 * @return The estimate.
 */
TripResult GetTrips(const TripFigures &figures)
{
	uint64_t ticks = static_cast<uint64_t>(figures.ticks_travel) + figures.ticks_station;
	if (ticks == 0 || figures.capacity == 0) return {};

	uint64_t trips = static_cast<uint64_t>(figures.ticks_year) * 16 / ticks;
	if (figures.full_load) trips = std::min<uint64_t>(trips, static_cast<uint64_t>(figures.cargo_there) * 16 / figures.capacity);
	if (trips == 0) return {};

	auto load = [&](uint cargo) { return static_cast<uint>(std::min<uint64_t>(figures.capacity, static_cast<uint64_t>(cargo) * 16 / trips)); };
	return {static_cast<uint>(trips), load(figures.cargo_there), load(figures.cargo_back)};
}

/**
 * Estimate the average rating when a single train collects the cargo, see GetStationRating.
 * @param ticks_away How long there is no train at the station.
 * @param ticks_cycle Time from one arrival to the next.
 * @param max_speed Speed of the train in km/h.
 * @return Rating in percent.
 */
uint GetServiceRating(uint32_t ticks_away, uint32_t ticks_cycle, uint max_speed)
{
	/* The rating for the time since the last pickup, and until when it is given. */
	static constexpr std::pair<uint32_t, uint> steps[] = {{3, 130}, {6, 95}, {12, 50}, {21, 25}};
	static constexpr uint32_t STEP_TICKS = 185;
	static constexpr uint OTHER = 30 + 33; ///< Not much is waiting, and the train is new.

	ticks_cycle = std::max({ticks_cycle, ticks_away, 1U});
	uint64_t sum = static_cast<uint64_t>(ticks_cycle - ticks_away) * steps[0].second;
	uint32_t begin = 0;
	for (auto [until, value] : steps) {
		uint32_t end = std::min(ticks_away, until * STEP_TICKS);
		if (end > begin) sum += static_cast<uint64_t>(end - begin) * value;
		begin = std::max(begin, end);
	}
	uint speed = max_speed > 85 ? (std::min(max_speed, 255U) - 85) / 4 : 0;
	return static_cast<uint>((sum / ticks_cycle + OTHER + speed) * 100 / 255);
}
