/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

/** @file touch_widget.h Types related to the touch bar widgets. */

#ifndef WIDGETS_TOUCH_WIDGET_H
#define WIDGETS_TOUCH_WIDGET_H

/** Widgets of the #TouchDockWindow class. */
enum TouchDockWidgets : WidgetID {
	WID_TD_PANEL, ///< The buttons.
};

/** Widgets of the #TouchSheetWindow class. */
enum TouchSheetWidgets : WidgetID {
	WID_TS_PANEL, ///< The tiles.
};

/** Widgets of the #FirstGameWindow class. */
enum FirstGameWidgets : WidgetID {
	WID_FG_PANEL, ///< Everything.
};

#endif /* WIDGETS_TOUCH_WIDGET_H */
