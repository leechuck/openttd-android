/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

/** @file train_estimate.h Estimates of what a train can do: travel time, cargo and number of trips. */

#ifndef TRAIN_ESTIMATE_H
#define TRAIN_ESTIMATE_H

/** What matters for the speed of a train. */
struct TrainFigures {
	uint32_t weight_empty = 0; ///< Weight without cargo in tonnes.
	uint32_t weight_cargo = 0; ///< Weight of the cargo of a full train in tonnes.
	uint32_t power = 0; ///< Power in hp.
	uint32_t max_te = 0; ///< Tractive effort in N.
	uint16_t max_speed = 0; ///< Top speed in km/h-ish.
	uint16_t air_drag = 0; ///< Air drag coefficient of the complete train, see GroundVehicleCache::cached_air_drag.
	uint16_t length = 0; ///< Length in 1/16 of a tile.
	bool maglev = false; ///< Whether there is no friction.
};

/** Piece of the way of a train; about one tile. */
struct RouteStep {
	uint16_t length = 16; ///< Length in 1/16 of a tile.
	int8_t climb = 0; ///< 1 for uphill, -1 for downhill.
	uint16_t max_speed = 0; ///< Speed limit in km/h-ish, 0 for none.
};

std::optional<uint32_t> GetTravelTicks(const TrainFigures &train, std::span<const RouteStep> route, bool full, uint8_t slope_steepness);

uint GetFreeCargo(uint production, uint transported, uint rating_percent, uint room_of_others);

/** What matters for the number of trips. */
struct TripFigures {
	uint32_t ticks_travel = 0; ///< Travel time for going there and back.
	uint32_t ticks_station = 0; ///< Time for loading and unloading.
	uint32_t ticks_year = 0; ///< Length of a year.
	uint capacity = 0; ///< Room for cargo.
	uint cargo_there = 0; ///< Cargo per year for the way there.
	uint cargo_back = 0; ///< Cargo per year for the way back.
	bool full_load = false; ///< Whether to wait for a full load before going there.
};

/** Result of #GetTrips. */
struct TripResult {
	uint trips_x16 = 0; ///< Number of times it goes there and back in 16 years.
	uint load_there = 0; ///< Average load on the way there.
	uint load_back = 0; ///< Average load on the way back.
};

TripResult GetTrips(const TripFigures &figures);
uint GetServiceRating(uint32_t ticks_away, uint32_t ticks_cycle, uint max_speed);

#endif /* TRAIN_ESTIMATE_H */
