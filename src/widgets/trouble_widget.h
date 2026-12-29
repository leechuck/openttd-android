/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

/** @file trouble_widget.h Types related to the trouble widgets. */

#ifndef WIDGETS_TROUBLE_WIDGET_H
#define WIDGETS_TROUBLE_WIDGET_H

/** Widgets of the #TroubleWindow class. */
enum TroubleWidgets : WidgetID {
	WID_TR_CAPTION, ///< Name of the train or station.
	WID_TR_TEXT, ///< What is wrong.
	WID_TR_REMEDY_SEL, ///< Shows #WID_TR_REMEDY if there is anything that may help.
	WID_TR_REMEDY, ///< Do what may help.
	WID_TR_SHOW, ///< Show the place, or the train again.
	WID_TR_OPEN, ///< Open the window in which the player can change something.
};

/** Widgets of the #RouteWindow class. */
enum TrainRouteWidgets : WidgetID {
	WID_RT_CAPTION, ///< Name of the train.
	WID_RT_TEXT, ///< About the stop.
	WID_RT_PREVIOUS, ///< Go to the previous stop.
	WID_RT_GO, ///< Let the train go here now.
	WID_RT_NEXT, ///< Go to the next stop.
	WID_RT_DIRECT, ///< Whether trains pass other stations without stopping.
	WID_RT_SERVICE, ///< Whether trains get service after this stop.
	WID_RT_ORDERS, ///< Open the orders.
};

#endif /* WIDGETS_TROUBLE_WIDGET_H */
