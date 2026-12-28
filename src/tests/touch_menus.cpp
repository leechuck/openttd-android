/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

/** @file touch_menus.cpp Tests that the interface for phones has everything the toolbar has. */

#include "../stdafx.h"

#include "../3rdparty/catch2/catch.hpp"

#include "../touch_dock.h"
#include "../touch_draw.h"

#include "../widgets/toolbar_widget.h"

#include "../safeguards.h"

TEST_CASE("TouchMenus - everything on the toolbar is in the dock")
{
	for (WidgetID widget = WID_TN_PAUSE; widget < WID_TN_END; widget++) {
		/* These are at the top of the screen, or are only there to switch between toolbars. */
		if (widget == WID_TN_PAUSE || widget == WID_TN_FAST_FORWARD || widget == WID_TN_SWITCH_BAR) continue;
		/* Their menus have only one entry. */
		bool single = widget == WID_TN_SUBSIDIES || widget == WID_TN_WATER || widget == WID_TN_AIR || widget == WID_TN_MUSIC_SOUND;
		INFO("widget " << widget);
		CHECK(IsInTouchMenus(widget, !single));
	}
}

TEST_CASE("TouchMenus - icons stay within their grid")
{
	for (uint8_t i = 0; i < to_underlying(TouchIcon::End); i++) {
		std::string_view shape = GetTouchIconShape(static_cast<TouchIcon>(i));
		INFO(shape);
		CHECK(!shape.empty());
		CHECK(shape.find_first_not_of("0123456789., ;o") == std::string_view::npos);
		float value = 0;
		std::string number;
		for (char c : std::string(shape) + " ") {
			if ((c >= '0' && c <= '9') || c == '.') {
				number += c;
				continue;
			}
			if (!number.empty()) value = std::max(value, std::stof(number));
			number.clear();
		}
		CHECK(value <= 23);
	}
}
