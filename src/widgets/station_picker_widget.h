/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

/** @file station_picker_widget.h Types related to the window to choose the stations of a new line. */

#ifndef WIDGETS_STATION_PICKER_WIDGET_H
#define WIDGETS_STATION_PICKER_WIDGET_H

/** Widgets of the #StationPickerWindow class. */
enum StationPickerWidgets : WidgetID {
	WID_SP_FROM, ///< Choose the station where trains load.
	WID_SP_TO, ///< Choose the station where they unload.
	WID_SP_LIST, ///< Pictures of all stations.
	WID_SP_TEXT, ///< What the station is good for.
	WID_SP_ROOM, ///< Whether there is room for it.
	WID_SP_TRACKS, ///< Number of platforms.
	WID_SP_TRACKS_LESS, ///< One platform less.
	WID_SP_TRACKS_MORE, ///< One platform more.
	WID_SP_LENGTH, ///< Length of the platforms.
	WID_SP_LENGTH_LESS, ///< Shorter.
	WID_SP_LENGTH_MORE, ///< Longer.
	WID_SP_DONE, ///< Close the window.
};

#endif /* WIDGETS_STATION_PICKER_WIDGET_H */
