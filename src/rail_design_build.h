/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

/** @file rail_design_build.h Functions to build ready-made layouts. */

#ifndef RAIL_DESIGN_BUILD_H
#define RAIL_DESIGN_BUILD_H

#include "bridge.h"
#include "command_type.h"
#include "rail_design.h"
#include "rail_type.h"
#include "tile_type.h"

/** One of the commands to build a layout. */
struct RailDesignStep {
	std::function<bool()> build; ///< Gives the command.
	TileIndex tile = INVALID_TILE; ///< When valid, there has to be a track here first.
	Track track = Track::Invalid; ///< The track that has to be there.

	bool IsPossible() const;
};

CommandCost CheckRailDesign(TileIndex tile, RailType railtype, const RailDesignSpec &spec, bool check_money = true);
void BuildRailDesign(TileIndex tile, RailType railtype, const RailDesignSpec &spec);

std::optional<BridgeType> GetRailBridgeType(uint length, uint speed);
std::deque<RailDesignStep> GetRailDesignSteps(TileIndex tile, RailType railtype, const RailDesignSpec &spec);

void TestRailDesigns(RailType railtype, uint8_t length);

#endif /* RAIL_DESIGN_BUILD_H */
