/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

/** @file first_game.h The guided first game: a card that explains playing step by step. */

#ifndef FIRST_GAME_H
#define FIRST_GAME_H

#include "tile_type.h"
#include "town_type.h"

struct Window;

static constexpr int FIRST_GAME_WINDOW = 2; ///< Window number of the card, of WindowClass::TouchBar.

/** What the card wants the player to touch. */
enum class FirstGameHint : uint8_t {
	None, ///< Nothing in particular.
	BuildMenu, ///< The button that opens the menu for building.
	NewRoute, ///< New route in that menu.
	Build, ///< The button that builds the route.
	Faster, ///< The button that lets time go faster.
	Tips, ///< The button for suggestions.
};


void StartFirstGame();
bool HasFirstGameHint(FirstGameHint hint);
std::span<const TileIndex> GetFirstGamePins();
std::string GetFirstGamePinName(TileIndex tile);
bool IsFirstGamePinTown(TownID town);
void PositionFirstGameCard(Window *w);

#endif /* FIRST_GAME_H */
