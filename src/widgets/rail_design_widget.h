/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

/** @file rail_design_widget.h Types related to the ready-made layout widgets. */

#ifndef WIDGETS_RAIL_DESIGN_WIDGET_H
#define WIDGETS_RAIL_DESIGN_WIDGET_H

/** Widgets of the #RailDesignWindow class. */
enum RailDesignWidgets : WidgetID {
	WID_RD_TYPE, ///< Dropdown with the layouts.
	WID_RD_PREVIEW, ///< Drawing of the layout.
	WID_RD_TEXT, ///< What the layout is good for.
	WID_RD_TRACKS, ///< Number of platforms.
	WID_RD_TRACKS_LESS, ///< Fewer platforms.
	WID_RD_TRACKS_MORE, ///< More platforms.
	WID_RD_LENGTH, ///< Length of the trains.
	WID_RD_LENGTH_LESS, ///< Shorter trains.
	WID_RD_LENGTH_MORE, ///< Longer trains.
	WID_RD_ROTATE, ///< Make a quarter turn.
	WID_RD_FLIP, ///< Use the mirror image.
};

#endif /* WIDGETS_RAIL_DESIGN_WIDGET_H */
