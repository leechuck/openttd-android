/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

/** @file route_planner_gui.h Window to plan and build a new railway line. */

#ifndef ROUTE_PLANNER_GUI_H
#define ROUTE_PLANNER_GUI_H

#include "economy_type.h"
#include "tile_type.h"

/** How far the player is with planning a line. */
struct RoutePlannerStatus {
	TileIndex from; ///< Where to load, or #INVALID_TILE.
	TileIndex to; ///< Where to deliver, or #INVALID_TILE.
	Money price; ///< Price of the plan, or 0 without one.
	bool building; ///< Whether it is being built.
};

void ShowRoutePlanner();
std::optional<RoutePlannerStatus> GetRoutePlannerStatus();

#endif /* ROUTE_PLANNER_GUI_H */
