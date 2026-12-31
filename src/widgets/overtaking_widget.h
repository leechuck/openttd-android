/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

/** @file overtaking_widget.h Types related to the overtaking widgets. */

#ifndef WIDGETS_OVERTAKING_WIDGET_H
#define WIDGETS_OVERTAKING_WIDGET_H

/** Widgets of the #OvertakingWindow class. */
enum OvertakingWidgets : WidgetID {
	WID_OT_TEXT, ///< What it is good for, and the price.
	WID_OT_CANCEL, ///< Do not build it.
	WID_OT_BUILD, ///< Build it.
};

#endif /* WIDGETS_OVERTAKING_WIDGET_H */
