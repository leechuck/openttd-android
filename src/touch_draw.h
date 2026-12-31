/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

/** @file touch_draw.h Drawing of the interface for phones: panels with round corners and line icons. */

#ifndef TOUCH_DRAW_H
#define TOUCH_DRAW_H

#include "gfx_type.h"

/** Colours of the interface for phones. */
struct TouchTheme {
	static constexpr Colour PAPER{0xFA, 0xFA, 0xF7}; ///< Panels.
	static constexpr Colour TILE{0xEB, 0xEE, 0xEE}; ///< Things to touch on panels.
	static constexpr Colour INK{0x1B, 0x26, 0x30}; ///< Icons on panels, and dark panels.
	static constexpr Colour ACCENT{0x12, 0x74, 0xD6}; ///< What is switched on.
	static constexpr Colour WARN{0xD9, 0x5B, 0x1E}; ///< Puts something away.
	static constexpr Colour HINT{0xF2, 0xB2, 0x2C}; ///< What the player should touch next.
	static constexpr Colour WINDOW{0x22, 0x2D, 0x38}; ///< Background of windows.
	static constexpr Colour BUTTON{0x39, 0x49, 0x58}; ///< Buttons in windows.
	static constexpr Colour FIELD{0x17, 0x20, 0x29}; ///< Lists and texts in windows.
	static constexpr Colour LINE{0x46, 0x57, 0x66}; ///< Lines in windows.
	static constexpr Colour WHITE{0xFF, 0xFF, 0xFF}; ///< Icons on dark panels.
	static constexpr Colour GREY{0x9A, 0xA4, 0xAA}; ///< Icons that can't be used now.
};

/** Icons of the interface for phones. */
enum class TouchIcon : uint8_t {
	Build, Train, Tracks, Tips, More, Pause, Play, Fast, Map, Road, Bus, Ship, Plane, Station, Tree, House, Factory, Coins, Save,
	Settings, Graph, Trophy, Flag, Book, Mail, Music, Info, Percent, Company, ZoomIn, ZoomOut, Back, Check, Ctrl, Tram, Sign, Compass, Cancel,
	End,
};

void DrawTouchPanel(const Rect &r, int radius, Colour colour);
void DrawTouchShade(const Rect &r, Colour colour, float strength);
void ClearTouchBackground(const Rect &r);
void DrawTouchIcon(const Rect &r, TouchIcon icon, Colour colour);
std::string_view GetTouchIconShape(TouchIcon icon);

#endif /* TOUCH_DRAW_H */
