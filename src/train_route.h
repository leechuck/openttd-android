/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

/** @file train_route.h Looks at the stops of trains, and changes how they go there. */

#ifndef TRAIN_ROUTE_H
#define TRAIN_ROUTE_H

#include "company_type.h"
#include "depot_type.h"
#include "economy_type.h"
#include "order_type.h"
#include "station_type.h"
#include "tile_type.h"
#include "vehicle_type.h"

struct Train;
struct TrackNode;

/** A place where a train goes. */
struct RouteStop {
	VehicleOrderID order; ///< The order.
	StationID station = StationID::Invalid(); ///< The station or waypoint.
	bool depot = false; ///< Whether this is a depot.
	TileIndex tile = INVALID_TILE; ///< Where it is; not known for the nearest depot.
};

/** All trains that go to the same places. */
struct TrainRoute {
	std::vector<StationID> stations; ///< The stations, in this order.
	std::vector<VehicleID> trains; ///< The trains.
	Money profit = 0; ///< What they earned last year.
};

std::vector<RouteStop> GetRouteStops(const Train *v);
std::vector<TileIndex> GetRouteWay(const Train *v);
std::vector<std::vector<TrackNode>> GetRouteLegs(const Train *v);
std::vector<TrainRoute> GetTrainRoutes(CompanyID company);

bool GoToStop(const Train *v, const RouteStop &stop, bool test);
bool IsDirectRoute(const Train *v);
bool SetDirectRoute(const Train *v, bool direct);
std::optional<VehicleOrderID> GetServiceAfter(const Train *v, const RouteStop &stop);
DepotID FindDepotAfter(const Train *v, const RouteStop &stop);
bool SetServiceAfter(const Train *v, const RouteStop &stop, bool service);
void ConsoleRoutes(CompanyID company, std::string_view what);

#endif /* TRAIN_ROUTE_H */
