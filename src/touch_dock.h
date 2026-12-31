/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

/** @file touch_dock.h The menus for phones: a dock with buttons, and the sheets they open. */

#ifndef TOUCH_DOCK_H
#define TOUCH_DOCK_H

#include "gfx_type.h"
#include "strings_type.h"
#include "window_type.h"

struct Window;

bool HasTouchTool();
void ShowTouchBar();
int PositionTouchBar(Window *w);
void PositionPhoneBar(Window *w);
int GetPhoneViewBottom();
int GetPhoneStatusWidth();
Point GetPhoneToolsPosition(int width, int height);
Rect GetTouchSheetArea();
bool IsTouchSheetOpen();
bool HasTouchSheetItem(StringID text);
bool CloseTouchSheet();
bool IsInTouchMenus(WidgetID widget, bool complete);
void DrawPhoneToolbar(const Rect &r);

#endif /* TOUCH_DOCK_H */
