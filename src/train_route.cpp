/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

/** @file train_route.cpp Looks at the stops of trains, and changes how they go there. */

#include "stdafx.h"

#include "train_route.h"

#include "command_func.h"
#include "company_func.h"
#include "console_func.h"
#include "core/backup_type.hpp"
#include "depot_base.h"
#include "order_base.h"
#include "order_cmd.h"
#include "station_base.h"
#include "track_map.h"
#include "train.h"

#include "table/strings.h"

#include "safeguards.h"

/** Get where a train goes, in the order of its visits. */
std::vector<RouteStop> GetRouteStops(const Train *v)
{
	std::vector<RouteStop> stops;
	if (v->orders == nullptr) return stops;
	for (VehicleOrderID i = 0; i < v->GetNumOrders(); i++) {
		const Order *order = v->GetOrder(i);
		switch (order->GetType()) {
			case OT_GOTO_STATION: case OT_GOTO_WAYPOINT:
				if (const BaseStation *st = BaseStation::GetIfValid(order->GetDestination().ToStationID()); st != nullptr) stops.push_back({i, st->index, false, st->train_station.tile != INVALID_TILE ? st->train_station.GetCentreTile() : st->xy});
				break;

			case OT_GOTO_DEPOT: {
				const Depot *depot = order->GetDepotActionType().Test(OrderDepotActionFlag::NearestDepot) ? nullptr : Depot::GetIfValid(order->GetDestination().ToDepotID());
				stops.push_back({i, StationID::Invalid(), true, depot != nullptr ? depot->xy : INVALID_TILE});
				break;
			}

			default: break;
		}
	}
	return stops;
}

/** Get where a train can stand after it has been at a stop. */
static std::vector<TrackNode> GetStopNodes(const RouteStop &stop)
{
	std::vector<TrackNode> nodes;
	if (stop.depot) {
		if (stop.tile != INVALID_TILE && IsRailDepotTile(stop.tile)) nodes.push_back({stop.tile, DiagDirToDiagTrackdir(GetRailDepotDirection(stop.tile))});
		return nodes;
	}
	const BaseStation *st = BaseStation::GetIfValid(stop.station);
	if (st == nullptr) return nodes;
	for (TileIndex tile : st->train_station) {
		if (!HasStationTileRail(tile) || GetStationIndex(tile) != stop.station) continue;
		Trackdir td = TrackToTrackdir(GetRailStationTrack(tile));
		nodes.push_back({tile, td});
		nodes.push_back({tile, ReverseTrackdir(td)});
	}
	return nodes;
}

/** Get the track a train uses between its stops. */
std::vector<TileIndex> GetRouteWay(const Train *v)
{
	std::vector<TileIndex> way;
	std::vector<RouteStop> stops = GetRouteStops(v);
	/* Nobody knows where the nearest depot will be. */
	std::erase_if(stops, [](const RouteStop &stop) { return stop.tile == INVALID_TILE; });
	if (stops.size() < 2) return way;
	for (size_t i = 0; i < stops.size(); i++) {
		const RouteStop &to = stops[(i + 1) % stops.size()];
		std::vector<TrackNode> start = GetStopNodes(stops[i]);
		if (start.empty()) continue;
		TrackMap map(start, v->owner, v->compatible_railtypes, true, Goal{to.station, to.depot ? to.tile : INVALID_TILE});
		if (map.goal < 0) continue;
		std::vector<TileIndex> part = map.GetWay(map.goal);
		way.insert(way.end(), part.begin(), part.end());
	}
	std::ranges::sort(way);
	way.erase(std::unique(way.begin(), way.end()), way.end());
	return way;
}

/** Get the pieces of track a train uses from each of its stops to the next, in this order. */
std::vector<std::vector<TrackNode>> GetRouteLegs(const Train *v)
{
	std::vector<std::vector<TrackNode>> legs;
	std::vector<RouteStop> stops = GetRouteStops(v);
	std::erase_if(stops, [](const RouteStop &stop) { return stop.tile == INVALID_TILE; });
	if (stops.size() < 2) return legs;
	for (size_t i = 0; i < stops.size(); i++) {
		const RouteStop &to = stops[(i + 1) % stops.size()];
		std::vector<TrackNode> start = GetStopNodes(stops[i]);
		if (start.empty()) continue;
		TrackMap map(start, v->owner, v->compatible_railtypes, true, Goal{to.station, to.depot ? to.tile : INVALID_TILE});
		std::vector<TrackNode> &leg = legs.emplace_back();
		for (int32_t j = map.goal; j >= 0; j = map.nodes[j].from) leg.push_back(map.nodes[j].node);
		std::ranges::reverse(leg);
	}
	return legs;
}

/** Get all routes of a company, the most profitable ones first. */
std::vector<TrainRoute> GetTrainRoutes(CompanyID company)
{
	std::map<std::vector<StationID>, TrainRoute> routes;
	for (const Train *v : Train::Iterate()) {
		if (!v->IsFrontEngine() || v->owner != company) continue;
		std::vector<StationID> stations;
		for (const RouteStop &stop : GetRouteStops(v)) {
			if (!stop.depot && Station::IsValidID(stop.station)) stations.push_back(stop.station);
		}
		if (stations.empty()) continue;
		/* It does not matter where the list begins. */
		std::ranges::rotate(stations, std::ranges::min_element(stations));
		TrainRoute &route = routes[stations];
		route.trains.push_back(v->index);
		route.profit += v->GetDisplayProfitLastYear();
		route.stations = std::move(stations);
	}
	std::vector<TrainRoute> result;
	for (auto &[key, route] : routes) result.push_back(std::move(route));
	std::ranges::stable_sort(result, std::greater{}, &TrainRoute::profit);
	return result;
}

/**
 * Let a train go straight to one of its stops.
 * @param test Whether to only find out whether that is possible.
 * @return Whether it is, or was, possible.
 */
bool GoToStop(const Train *v, const RouteStop &stop, bool test)
{
	if (v->owner != _local_company || stop.order >= v->GetNumOrders()) return false;
	Backup<CompanyID> cur_company(_current_company, _local_company);
	bool result = test ? Command<Commands::SkipToOrder>::Do({}, v->index, stop.order).Succeeded() :
			Command<Commands::SkipToOrder>::Post(STR_ERROR_CAN_T_SKIP_TO_ORDER, v->tile, v->index, stop.order);
	cur_company.Restore();
	return result;
}

/** Whether a train passes all stations between its stops without stopping. */
bool IsDirectRoute(const Train *v)
{
	std::vector<RouteStop> stops = GetRouteStops(v);
	return std::ranges::all_of(stops, [v](const RouteStop &stop) { return v->GetOrder(stop.order)->GetNonStopType().Test(OrderNonStopFlag::NonStop); });
}

/**
 * Set whether a train, and those that share its orders, stops at stations between its stops.
 * @param direct Whether it does not.
 * @return Whether the commands were given.
 */
bool SetDirectRoute(const Train *v, bool direct)
{
	if (v->owner != _local_company) return false;
	bool result = true;
	for (const RouteStop &stop : GetRouteStops(v)) {
		OrderNonStopFlags flags = v->GetOrder(stop.order)->GetNonStopType();
		if (flags.Test(OrderNonStopFlag::NonStop) == direct) continue;
		flags.Flip(OrderNonStopFlag::NonStop);
		result &= Command<Commands::ModifyOrder>::Post(STR_ERROR_CAN_T_MODIFY_THIS_ORDER, v->tile, v->index, stop.order, MOF_NON_STOP, flags.base());
	}
	return result;
}

/** Get the order for service that follows a stop, if any. */
std::optional<VehicleOrderID> GetServiceAfter(const Train *v, const RouteStop &stop)
{
	VehicleOrderID n = v->GetNumOrders();
	for (VehicleOrderID i = 1; i < n; i++) {
		VehicleOrderID index = (stop.order + i) % n;
		const Order *order = v->GetOrder(index);
		if (order->IsType(OT_IMPLICIT)) continue;
		if (!order->IsType(OT_GOTO_DEPOT) || order->GetDepotActionType().Any({OrderDepotActionFlag::Halt, OrderDepotActionFlag::Unbunch})) return std::nullopt;
		return index;
	}
	return std::nullopt;
}

/** Find the nearest depot that a train can reach from a stop, or \c DepotID::Invalid(). */
DepotID FindDepotAfter(const Train *v, const RouteStop &stop)
{
	std::vector<TrackNode> start = GetStopNodes(stop);
	if (start.empty()) return DepotID::Invalid();
	TrackMap map(start, v->owner, v->compatible_railtypes, true, [](const TrackNode &node) { return IsRailDepotTile(node.tile); });
	return map.goal >= 0 ? GetDepotIndex(map.nodes[map.goal].node.tile) : DepotID::Invalid();
}

/**
 * Set whether a train, and those that share its orders, gets service after a stop when it needs that.
 * @param service Whether it does.
 * @return Whether the command was given.
 */
bool SetServiceAfter(const Train *v, const RouteStop &stop, bool service)
{
	if (v->owner != _local_company || stop.depot || stop.order >= v->GetNumOrders()) return false;
	std::optional<VehicleOrderID> old = GetServiceAfter(v, stop);
	if (old.has_value() == service) return false;
	if (!service) return Command<Commands::DeleteOrder>::Post(STR_ERROR_CAN_T_DELETE_THIS_ORDER, v->tile, v->index, *old);

	DepotID depot = FindDepotAfter(v, stop);
	if (depot == DepotID::Invalid()) return false;
	Order order;
	OrderNonStopFlags non_stop = v->GetOrder(stop.order)->GetNonStopType();
	non_stop.Reset(OrderNonStopFlag::GoVia);
	order.MakeGoToDepot(depot, {OrderDepotTypeFlag::PartOfOrders, OrderDepotTypeFlag::Service}, non_stop);
	return Command<Commands::InsertOrder>::Post(STR_ERROR_CAN_T_INSERT_NEW_ORDER, v->tile, v->index, static_cast<VehicleOrderID>(stop.order + 1), order);
}

/**
 * Print all routes, or change them, for testing.
 * @param company Whose routes; has to be the local company to change them.
 * @param what What to do with the first train of each route: \c direct, \c stopping, \c service, \c no_service, \c skip, or nothing.
 */
void ConsoleRoutes(CompanyID company, std::string_view what)
{
	for (const TrainRoute &route : GetTrainRoutes(company)) {
		const Train *v = Train::Get(route.trains.front());
		std::vector<RouteStop> stops = GetRouteStops(v);
		if (what == "direct" || what == "stopping") {
			IConsolePrint(CC_DEFAULT, "DONE {} {}", what, SetDirectRoute(v, what == "direct"));
		} else if (what == "service" || what == "no_service") {
			IConsolePrint(CC_DEFAULT, "DONE {} {}", what, SetServiceAfter(v, stops.front(), what == "service"));
		} else if (what == "skip") {
			for (const RouteStop &stop : stops) {
				if (!GoToStop(v, stop, true)) continue;
				IConsolePrint(CC_DEFAULT, "DONE skip {} {}", stop.order, GoToStop(v, stop, false));
				break;
			}
		}
		stops = GetRouteStops(v);
		std::string list;
		for (const RouteStop &stop : stops) list += fmt::format(" {}{}", stop.depot ? "depot" : "station", stop.depot ? 0 : stop.station.base());
		IConsolePrint(CC_DEFAULT, "ROUTE trains {} sharing {} stops{} current {} direct {} service {} way {} since service {}", route.trains.size(), v->orders->GetNumVehicles(), list, v->cur_real_order_index,
				IsDirectRoute(v), GetServiceAfter(v, stops.front()).has_value(), GetRouteWay(v).size(), (TimerGameEconomy::date - v->date_of_last_service).base());
	}
}
