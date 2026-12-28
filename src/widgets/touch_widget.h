/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

/** @file touch_widget.h Types related to the touch bar widgets. */

#ifndef WIDGETS_TOUCH_WIDGET_H
#define WIDGETS_TOUCH_WIDGET_H

/** Widgets of the #TouchBarWindow class. */
enum TouchBarWidgets : WidgetID {
	WID_TB_CTRL,     ///< Toggle for the Ctrl key.
	WID_TB_ESTIMATE, ///< Toggle for the Shift key.
	WID_TB_STOP,     ///< Put away the tool, or close the front window.
};

#endif /* WIDGETS_TOUCH_WIDGET_H */
