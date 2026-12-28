/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

/** @file rail_design.h Ready-made layouts of stations and junctions. */

#ifndef RAIL_DESIGN_H
#define RAIL_DESIGN_H

#include "direction_type.h"
#include "signal_type.h"
#include "track_type.h"

/** The ready-made layouts. */
enum class RailDesignType : uint8_t {
	Terminus, ///< Trains enter and leave at the same side.
	RoRo, ///< Trains enter at one side, and leave at the other.
	RoRoWaiting, ///< Like #RoRo, with room for a train to wait before and after the platforms.
	DriveThrough, ///< Platforms for both directions of a double track line.
	PassingLoop, ///< Lets trains pass each other on a single track.
	Junction, ///< Branch of a double track line.
	Depot, ///< Depot next to a one-way track.
	SidePlatform, ///< Platform next to a line, so other trains can pass.
	End, ///< End marker.
};

/** The choices for a layout. */
struct RailDesignSpec {
	static constexpr uint8_t MAX_TRACKS = 8; ///< The highest number of platforms, per direction for #RailDesignType::DriveThrough.
	static constexpr uint8_t MAX_LENGTH = 16; ///< The longest trains in tiles.

	RailDesignType type = RailDesignType::Terminus; ///< Which layout.
	uint8_t tracks = 2; ///< Number of platforms.
	uint8_t length = 4; ///< Length of the longest train in tiles.
	uint8_t rotation = 0; ///< Number of quarter turns.
	bool flipped = false; ///< Whether to build the mirror image.

	bool IsValid() const;
	bool HasTracks() const;
	bool HasLength() const;
};

/** Contents of a single tile of a layout. */
struct RailDesignTile {
	/** A signal. */
	struct Signal {
		Trackdir trackdir; ///< The trains it is for.
		SignalType type; ///< The type of signal.
	};

	int x = 0; ///< X offset from the northern corner.
	int y = 0; ///< Y offset from the northern corner.
	TrackBits tracks{}; ///< Tracks to be built, also set for platforms.
	bool platform = false; ///< Whether this is part of the station.
	DiagDirection depot = DiagDirection::Invalid; ///< Direction of the exit of the depot, if there is one.
	std::vector<Signal> signals; ///< Signals to be built.
};

/** Place where the player has to connect the rest of the network. */
struct RailDesignPort {
	int x; ///< X offset from the northern corner.
	int y; ///< Y offset from the northern corner.
	DiagDirection side; ///< The side of the tile.
	bool entrance; ///< Whether trains can enter here.
	bool exit; ///< Whether trains can leave here.
};

/** A complete layout. */
struct RailDesign {
	std::vector<RailDesignTile> tiles; ///< All tiles, sorted by position.
	std::vector<RailDesignPort> ports; ///< All connections.
	int width = 0; ///< Size in X direction.
	int height = 0; ///< Size in Y direction.

	const RailDesignTile *Find(int x, int y) const;
};

RailDesign GetRailDesign(const RailDesignSpec &spec);

#endif /* RAIL_DESIGN_H */
