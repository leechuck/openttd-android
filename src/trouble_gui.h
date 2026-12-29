/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

/** @file trouble_gui.h Shows what is wrong with trains and stations. */

#ifndef TROUBLE_GUI_H
#define TROUBLE_GUI_H

#include "station_type.h"
#include "vehicle_type.h"

struct Trouble;

void ShowTroubleWindow(VehicleID train);
void ShowTroubleWindow(StationID station);
std::string GetTroubleText(const Trouble &trouble);
std::span<const Trouble> GetTroubleMarks();

#endif /* TROUBLE_GUI_H */
