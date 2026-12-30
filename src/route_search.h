/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

/** @file route_search.h Finds a good way for a new railway line. Does not need a game, so it can be tested. */

#ifndef ROUTE_SEARCH_H
#define ROUTE_SEARCH_H

#include <queue>
#include <unordered_map>
#include <unordered_set>

#include "direction_type.h"
#include "track_type.h"

/** What is built at a step of the way. */
enum class RoutePieceKind : uint8_t { Track, Bridge, Tunnel };

/** A bridge or tunnel that could be built. */
struct RouteSpan {
	uint32_t end; ///< The tile with the other end.
	uint32_t price; ///< Price of all of it.
	uint16_t slowness; ///< Travel time in percent of that of normal track.
	RoutePieceKind kind = RoutePieceKind::Bridge; ///< What it is.
};

/**
 * What the search has to know about the land. Tiles are numbered row by row, like \c TileIndex.
 * Tracks of neighbouring tiles always meet at the height of the highest corner of the edge between them.
 */
class RouteLand {
public:
	virtual ~RouteLand() = default;

	virtual uint GetWidth() const = 0;
	virtual uint GetHeight() const = 0;
	/** Get the price of a piece of track on flat and empty land; nothing is cheaper. */
	virtual uint32_t GetFlatPrice() const = 0;
	/** Get the price of a piece of track, or \c std::nullopt if it can't be built. */
	virtual std::optional<uint32_t> GetTrackPrice(uint32_t cell, Track track) = 0;
	/** Get the height of the highest corner at a side of a tile. */
	virtual int GetEdgeHeight(uint32_t cell, DiagDirection side) = 0;
	/** Get the useful bridges that begin at a tile. Valid until the next call. */
	virtual std::span<const RouteSpan> GetBridges(uint32_t cell, DiagDirection dir) = 0;
	/** Get the tunnel that begins at a tile. */
	virtual std::optional<RouteSpan> GetTunnel(uint32_t cell, DiagDirection dir) = 0;
	/** Get how much a tile should be avoided, as extra length in 1/100 of a tile. */
	virtual uint32_t GetDislike([[maybe_unused]] uint32_t cell) { return 0; }

	/** Whether a train can use track that is there already. */
	virtual bool CanReuse([[maybe_unused]] uint32_t cell, [[maybe_unused]] Trackdir td) { return false; }
	/** Get the bridge or tunnel that is there already and can be used. */
	virtual std::optional<RouteSpan> GetReusedSpan([[maybe_unused]] uint32_t cell, [[maybe_unused]] DiagDirection dir) { return std::nullopt; }
	/** Get how expensive track that is there already seems, in percent of new track on flat land. 100 if there is none. */
	virtual uint32_t GetReusePercent() const { return 100; }
};

/** What is important to the player. Only the proportion counts. */
struct RouteWeights {
	uint8_t shortest = 1; ///< Few tiles.
	uint8_t fastest = 1; ///< Little travel time.
	uint8_t cheapest = 1; ///< Low price.
	uint8_t reuse = 0; ///< How much to use what is there already, from 0 (not at all) to 100. Independent of the others.
	uint8_t room = 0; ///< How much space to keep free beside stations, from 0 to 100. Not for the search itself.
};

/** End of a platform that the line can be connected to. */
struct RouteEnd {
	uint32_t cell; ///< The last tile of the platform.
	DiagDirection dir; ///< Direction of a train that goes along the route.
	uint32_t price = 0; ///< Price of the platform.
	uint8_t length = 1; ///< Length of the platform, which the line must not cross.
	uint32_t dislike = 0; ///< How much longer the way may be to avoid it, like RouteLand::GetDislike.
};

/** A step of the way. */
struct RoutePiece {
	RoutePieceKind kind = RoutePieceKind::Track; ///< What to build.
	uint32_t cell = 0; ///< The first tile.
	uint32_t end = 0; ///< The last tile, different for bridges and tunnels.
	Trackdir trackdir = Trackdir::Invalid; ///< Track and direction of travel.
	int8_t climb = 0; ///< 1 for uphill, -1 for downhill.
	uint32_t price = 0; ///< The price.
	bool reused = false; ///< Whether it is there already.
	bool joins = false; ///< Whether it is new track on a tile with other track. Set by the planner.
};

/** The way that was found. */
struct RouteResult {
	std::vector<RoutePiece> pieces; ///< Everything between the platforms.
	size_t from = 0; ///< Which of the possible starts is used.
	size_t to = 0; ///< Which of the possible ends is used.
	uint32_t length = 0; ///< Length in 1/100 of a tile.
	uint32_t time = 0; ///< Travel time, compared with 1/100 of a straight and flat tile.
	uint64_t price = 0; ///< Price including the platforms.
	uint32_t cost = 0; ///< How good it is according to the weights; lower is better.
};

/** How far the search is. */
enum class RouteStatus : uint8_t {
	Searching, ///< Not finished yet.
	Found, ///< There is a result.
	NoWay, ///< There is no way.
	TooFar, ///< Gave up, because it takes too much time and memory.
};

/** Search for the best way between platforms, in small steps. */
class RouteSearch {
public:
	static constexpr size_t MAX_PINS = 3; ///< Number of points the player can choose.
	static constexpr size_t MAX_VISITED = 3000000; ///< When to give up.

	RouteSearch(RouteLand &land, RouteWeights weights, std::vector<RouteEnd> from, std::vector<RouteEnd> to, std::vector<uint32_t> pins = {}, size_t max_visited = MAX_VISITED);

	RouteStatus Step(uint nodes);

	/** Get the way, once it was found. */
	const RouteResult &GetResult() const { return this->result; }
	/** Get the number of steps that were examined. */
	size_t GetVisited() const { return this->visited; }

private:
	using Key = uint32_t; ///< Number of pins passed, tile, and trackdir; or a platform.

	static constexpr Key START = 1U << 31; ///< Marks a platform to start from.
	static constexpr Key GOAL = 1U << 30; ///< Marks a platform to go to.
	static constexpr uint PAGE_BITS = 5; ///< Size of a page in one direction.

	/** The best known way to a place. */
	struct Node {
		uint32_t cost = UINT32_MAX; ///< Cost from the start.
		Key parent = 0; ///< Where it comes from.
		RoutePieceKind kind = RoutePieceKind::Track; ///< How it comes here.
	};
	using Page = std::array<Node, 16U << (2 * PAGE_BITS)>; ///< The nodes of a square of tiles.

	/** Something to examine later. */
	struct Entry {
		uint32_t estimate; ///< Cost of the complete way, at least.
		uint32_t cost; ///< Cost until here.
		Key key; ///< The node.

		bool operator<(const Entry &other) const { return std::tie(this->estimate, other.cost) > std::tie(other.estimate, this->cost); }
	};

	/** A rectangle of tiles, including the ends. */
	struct Area {
		int left, top, right, bottom;
		bool Overlaps(const Area &o) const { return this->left <= o.right && o.left <= this->right && this->top <= o.bottom && o.top <= this->bottom; }
	};

	RouteLand &land; ///< The land.
	std::vector<RouteEnd> from; ///< Possible starts.
	std::vector<RouteEnd> to; ///< Possible ends.
	std::vector<uint32_t> pins; ///< Tiles to go through.
	size_t max_visited; ///< When to give up.
	int width; ///< Size of the map.
	int height; ///< Size of the map.
	uint32_t flat_price; ///< Price that counts as 100.
	uint32_t weight_short, weight_fast, weight_cheap; ///< Together 256.
	Area goal_area; ///< Around all of #to.
	bool strict; ///< Whether to look for tiles that are used twice all the time.

	std::vector<std::unique_ptr<Page>> pages; ///< The nodes that were reached.
	std::vector<Node> goals; ///< The nodes for #to.
	std::priority_queue<Entry> queue; ///< What to examine.
	size_t visited = 0; ///< Number of nodes that were examined.
	RouteResult result; ///< The way.

	void Begin();
	Node &GetNode(Key key);
	Key MakeKey(size_t passed, uint32_t cell, Trackdir td) const { return (static_cast<Key>(passed) << 28) | (cell << 4) | to_underlying(td); }
	static uint32_t KeyCell(Key key) { return (key & 0xFFFFFFF) >> 4; }
	static Trackdir KeyTrackdir(Key key) { return static_cast<Trackdir>(key & 0xF); }
	static size_t KeyPassed(Key key) { return key >> 28; }

	Area MakeArea(uint32_t a, uint32_t b) const;
	Area GetPlatformArea(const RouteEnd &end, bool start) const;
	Area GetNodeArea(Key key);
	uint32_t Move(uint32_t cell, DiagDirection dir) const;
	bool IsUsedBefore(Key key, const Area &area);
	uint32_t GetPriceMeasure(uint32_t price) const;
	uint32_t GetCost(uint32_t length, uint32_t time, uint32_t price) const;
	uint32_t GetReuseCost(uint32_t length, uint32_t time) const;
	uint32_t Estimate(uint32_t cell, size_t passed) const;
	void Reach(Key parent, uint32_t cost, RoutePieceKind kind, uint32_t first, uint32_t cell, Trackdir td, uint32_t step);
	void Examine(Key key, uint32_t cost);
	uint32_t GetTrackTime(Key parent, uint32_t cell, Trackdir td);
	bool Finish(Key goal);
};

Direction TrackdirToDirection(Trackdir td);

#endif /* ROUTE_SEARCH_H */
