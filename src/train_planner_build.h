/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

/** @file train_planner_build.h Buys suggested trains. */

#ifndef TRAIN_PLANNER_BUILD_H
#define TRAIN_PLANNER_BUILD_H

#include "train_planner.h"
#include "vehicle_type.h"

bool BuyPlannedTrain(const TrainPlan &plan);
bool IsBuyingTrain();
bool TrainPlannerBuilt(const CommandCost &result, VehicleID vehicle);
std::string GetPlannedStopName(const PlannedStop &stop);
void ConsolePlanTrains(PlanStyle style, std::optional<uint32_t> buy);

#endif /* TRAIN_PLANNER_BUILD_H */
