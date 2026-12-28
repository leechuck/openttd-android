/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

/** @file train_planner_widget.h Types related to the train planner widgets. */

#ifndef WIDGETS_TRAIN_PLANNER_WIDGET_H
#define WIDGETS_TRAIN_PLANNER_WIDGET_H

/** Widgets of the #TrainPlannerWindow class. */
enum TrainPlannerWidgets : WidgetID {
	WID_TP_CAPTION, ///< Caption of the window.
	WID_TP_PLANE, ///< Shows the list or the details.
	WID_TP_PROFIT, ///< Best profit.
	WID_TP_CHEAPEST, ///< Lowest price.
	WID_TP_FASTEST, ///< Shortest travel time.
	WID_TP_LIST, ///< The suggestions.
	WID_TP_SCROLLBAR, ///< Scrollbar of the suggestions.
	WID_TP_PICK, ///< Choose track on the map.
	WID_TP_TITLE, ///< What is carried.
	WID_TP_ENGINE, ///< The engine.
	WID_TP_ENGINE_CHANGE, ///< Choose another engine.
	WID_TP_WAGONS, ///< The wagons.
	WID_TP_LESS, ///< One wagon less.
	WID_TP_MORE, ///< One wagon more.
	WID_TP_FROM, ///< Where to load.
	WID_TP_FROM_CHANGE, ///< Load elsewhere.
	WID_TP_TO, ///< Where to unload.
	WID_TP_TO_CHANGE, ///< Unload elsewhere.
	WID_TP_DETAILS, ///< Time and what is built.
	WID_TP_TOTAL, ///< Price.
	WID_TP_YEARLY, ///< Profit.
	WID_TP_BACK, ///< Return to the list.
	WID_TP_BUY, ///< Buy it.
};

#endif /* WIDGETS_TRAIN_PLANNER_WIDGET_H */
