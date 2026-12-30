/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

/** @file own_track.h What the track of the player looks like, to connect new lines to it. */

#ifndef OWN_TRACK_H
#define OWN_TRACK_H

#include <set>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include "direction_type.h"
#include "rail_type.h"
#include "station_type.h"
#include "station_type.h"
#include "tile_type.h"
#include "track_type.h"

/** How trains use some connected track. */
enum class TrackUse : uint8_t {
	None, ///< New lines have to keep away.
	Both, ///< Trains go in both directions, and never wait where others have to pass.
	OneWay, ///< There are one-way path signals.
};

/** A train that uses a part of the track. */
struct TrackUser {
	uint32_t cycle; ///< About how long it needs for its orders, in ticks.
	uint32_t hold; ///< About how long of this it is in that part.
};

/** The connected track of the local company, as it is now. */
class OwnTrack {
public:
	explicit OwnTrack(RailType railtype);

	TrackUse GetUse(TileIndex tile) const;
	bool HasUse(TrackUse use) const;
	bool CanFollow(TileIndex tile, Trackdir td) const;
	bool CanConnect(TileIndex tile) const;
	void OpenStation(StationID station);
	TileIndex FindDepot(const std::set<TileIndex> &tiles) const;
	bool NeedsDepotBefore(StationID station, const std::set<TileIndex> &way) const;
	bool CanLeaveTo(StationID station, TileIndex tile, Trackdir td) const;
	std::set<std::pair<TileIndex, Trackdir>> GetApproach(StationID station, bool away) const;
	bool IsWaitingPlace(TileIndex tile, uint length) const;
	uint GetFreePlaces(const std::set<TileIndex> &tiles) const;
	std::vector<TrackUser> GetUsers(const std::set<TileIndex> &tiles) const;
	std::vector<std::pair<TileIndex, Trackdir>> GetWrongSignals(const std::set<TileIndex> &tiles) const;
	std::pair<std::vector<std::pair<TileIndex, Trackdir>>, bool> GetMissingSignals(const std::set<TileIndex> &tiles) const;
	std::vector<TileIndex> GetConnected(const std::set<TileIndex> &tiles) const;

private:
	using Position = std::pair<TileIndex, Trackdir>; ///< Where a train is, and where it goes.

	/** What is known about a tile. */
	struct Tile {
		uint network = 0; ///< Which of #networks it is part of.
		TrackdirBits allowed{}; ///< For one-way track: where trains go.
	};

	/** Some connected track. */
	struct Network {
		TrackUse use = TrackUse::Both; ///< How it is used.
		std::vector<TileIndex> tiles; ///< All of it.
		std::vector<Position> signals; ///< All signals, with the trains they are for.
	};

	RailType railtype; ///< The type of track that can be used.
	std::unordered_map<uint32_t, Tile> tiles; ///< All tiles.
	std::vector<Network> networks; ///< All connected track.
	std::unordered_set<uint32_t> open; ///< Track in front of stations that get another platform.

	std::vector<Position> GetNext(Position from) const;
	void Collect(TileIndex start);
	bool LeadsToOtherDirection(Position signal) const;
	bool HasSinglePlatforms(const Network &network) const;
	void MarkDirections(Position signal, bool forward);
	std::set<TileIndex> GetBehind(Position signal) const;
	std::set<TileIndex> GetWay(StationID from, StationID to) const;
	uint CountTrains(const std::set<TileIndex> &behind) const;
	bool IsSafe(const Network &network) const;
};

TrackBits GetOwnTrackBits(TileIndex tile);

#endif /* OWN_TRACK_H */
