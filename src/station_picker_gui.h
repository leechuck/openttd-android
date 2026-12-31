/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

/** @file station_picker_gui.h Function to choose the stations of a new line. */

#ifndef STATION_PICKER_GUI_H
#define STATION_PICKER_GUI_H

#include "route_planner.h"
#include "window_type.h"

void ShowStationPicker(Window *parent, TileIndex from, TileIndex to, RouteWeights weights, RouteOptions &options, std::function<void()> on_change);

#endif /* STATION_PICKER_GUI_H */
