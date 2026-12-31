/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

/** @file route_planner_widget.h Types related to the route planner widgets. */

#ifndef WIDGETS_ROUTE_PLANNER_WIDGET_H
#define WIDGETS_ROUTE_PLANNER_WIDGET_H

/** Widgets of the #RoutePlannerWindow class. */
enum RoutePlannerWidgets : WidgetID {
	WID_RP_CAPTION, ///< Caption of the window.
	WID_RP_HELP_SEL, ///< Only there while choosing places, so that the window is small then.
	WID_RP_PLAN_SEL, ///< Only there when there are places.
	WID_RP_HELP, ///< What to do.
	WID_RP_SHORTEST, ///< Only a short line.
	WID_RP_FASTEST, ///< Only a fast line.
	WID_RP_CHEAPEST, ///< Only a cheap line.
	WID_RP_BAR_SHORT, ///< How important it is that the line is short.
	WID_RP_BAR_FAST, ///< How important it is that the line is fast.
	WID_RP_BAR_CHEAP, ///< How important it is that the line is cheap.
	WID_RP_BAR_REUSE, ///< How much to use track that is there already.
	WID_RP_BAR_ROOM, ///< How much space to keep beside stations.
	WID_RP_TRACKS, ///< Which tracks the line has.
	WID_RP_OPTIONS, ///< Show the other options instead of the bars, or the bars again.
	WID_RP_LEFT_SEL, ///< Either the bars or the other options.
	WID_RP_OPTION_PASSING, ///< Number of passing places.
	WID_RP_OPTION_SIGNALS, ///< Distance between signals.
	WID_RP_OPTION_STATIONS, ///< Which stations to use.
	WID_RP_OPTION_CROSSINGS, ///< How to cross other track.
	WID_RP_OPTION_DEPOT, ///< Which depot to use.
	WID_RP_ENDS, ///< Choose the stations at both ends.
	WID_RP_OPTIONS_RESET, ///< Everything as it was at first.
	WID_RP_TITLE, ///< What is carried.
	WID_RP_CARGO_CHANGE, ///< Choose another cargo.
	WID_RP_ENGINE, ///< The engine.
	WID_RP_ENGINE_CHANGE, ///< Choose another engine.
	WID_RP_WAGONS, ///< The wagons.
	WID_RP_LESS, ///< One wagon less.
	WID_RP_MORE, ///< One wagon more.
	WID_RP_TRAINS, ///< Number of trains.
	WID_RP_TRAINS_LESS, ///< One train less.
	WID_RP_TRAINS_MORE, ///< One train more.
	WID_RP_DETAILS, ///< Length and time, or what went wrong.
	WID_RP_TOTAL, ///< Price.
	WID_RP_YEARLY, ///< Profit.
	WID_RP_RESTART, ///< Choose the places again.
	WID_RP_BUILD, ///< Build it.
	WID_RP_ACTION_SEL, ///< The usual buttons, or those after a failure.
	WID_RP_AROUND, ///< Remove what was built and look for another line.
	WID_RP_KEEP, ///< Keep what was built.
	WID_RP_REMOVE, ///< Remove what was built.
};

#endif /* WIDGETS_ROUTE_PLANNER_WIDGET_H */
