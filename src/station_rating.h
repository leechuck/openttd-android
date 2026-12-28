/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

/** @file station_rating.h Calculation of the rating of a cargo at a station. */

#ifndef STATION_RATING_H
#define STATION_RATING_H

#include "cargotype.h"
#include "station_base.h"

/** What the rating of a cargo at a station consists of; 255 is 100%. */
struct StationRating {
	static constexpr int MAX_SPEED = 42; ///< Best value for #speed.
	static constexpr int MAX_PICKUP = 130; ///< Best value for #pickup.
	static constexpr int MIN_WAITING = -90; ///< Worst value for #waiting.
	static constexpr int MAX_WAITING = 40; ///< Best value for #waiting.
	static constexpr int MAX_AGE = 33; ///< Best value for #age.
	static constexpr int MAX_STATUE = 26; ///< Best value for #statue.

	std::optional<int> custom; ///< Replaces #speed, #pickup, and #waiting, when a NewGRF calculates it.
	int speed = 0; ///< For the speed of the last vehicle.
	int pickup = 0; ///< For the time since the last vehicle.
	int waiting = 0; ///< For the amount of waiting cargo.
	int age = 0; ///< For the age of the last vehicle.
	int statue = 0; ///< For having a statue in the town.

	/**
	 * Get the rating to which the current rating slowly changes.
	 * @return The rating, which may be outside of the 0..255 range.
	 */
	int Total() const { return this->custom.value_or(this->speed + this->pickup + this->waiting) + this->age + this->statue; }
};

StationRating GetStationRating(const Station *st, const CargoSpec *cs, const GoodsEntry *ge);

#endif /* STATION_RATING_H */
