/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

/** @file route_planner.h Plans new railway lines between two places. */

#ifndef ROUTE_PLANNER_H
#define ROUTE_PLANNER_H

#include "bridge.h"
#include "rail_type.h"
#include "own_track.h"
#include "route_search.h"
#include "tile_type.h"
#include "train_planner.h"

/** How a line crosses other track of the player. */
enum class RouteCrossings : uint8_t {
	Automatic, ///< Whatever is best.
	Apart, ///< Only with a bridge or a tunnel.
};

/**
 * The land of the game, for the local company. Asks the regular commands, and remembers the answers,
 * so it should not be kept while the game goes on for long.
 */
class GameRouteLand : public RouteLand {
public:
	GameRouteLand(RailType railtype, uint wanted_speed);

	uint GetWidth() const override;
	uint GetHeight() const override;
	uint32_t GetFlatPrice() const override;
	std::optional<uint32_t> GetTrackPrice(uint32_t cell, Track track) override;
	int GetEdgeHeight(uint32_t cell, DiagDirection side) override;
	std::span<const RouteSpan> GetBridges(uint32_t cell, DiagDirection dir) override;
	std::optional<RouteSpan> GetTunnel(uint32_t cell, DiagDirection dir) override;
	uint32_t GetDislike(uint32_t cell) override;

	/** Forget which tiles are taken. */
	void ClearTaken();
	/** Never cross other track on a tile. */
	void Ban(TileIndex tile) { this->banned.insert(tile.base()); }
	/** Forget about these tiles. */
	void ClearBanned() { this->banned.clear(); }
	/** Do not go along some track, given with the direction of the trains. */
	void SetForbidden(std::set<std::pair<TileIndex, Trackdir>> forbidden) { this->forbidden = std::move(forbidden); }
	void SetCrossings(RouteCrossings crossings) { this->crossings = crossings; }
	void Take(TileArea area, bool pass_over);
	void TakeLine(std::span<const RoutePiece> pieces, bool stay_beside);
	void AllowBack(std::span<const RoutePiece> pieces);
	void SetRoom(std::unordered_set<uint32_t> room) { this->room = std::move(room); }
	void SetReuse(const OwnTrack *own, TrackUse use, uint8_t reuse);
	void FindJoins(RouteResult &result) const;

	bool CanReuse(uint32_t cell, Trackdir td) override;
	std::optional<RouteSpan> GetReusedSpan(uint32_t cell, DiagDirection dir) override;
	uint32_t GetReusePercent() const override { return this->reuse_percent; }

	std::optional<BridgeType> GetBridgeType(uint length) const;

private:
	static constexpr uint PAGE_SIZE = 1024; ///< Number of tiles in a row that are kept together.
	static constexpr uint MAX_BRIDGE_ENDS = 3; ///< Number of bridges from one tile that are considered.
	static constexpr uint32_t UNKNOWN = 0; ///< Not asked yet.
	static constexpr uint32_t IMPOSSIBLE = UINT32_MAX; ///< Can't be built.
	using Page = std::array<std::array<uint32_t, 6>, PAGE_SIZE>; ///< Prices for each track.

	RailType railtype; ///< What to build.
	uint wanted_speed; ///< Bridges should allow this speed if possible.
	std::vector<std::unique_ptr<Page>> prices; ///< Prices of track.
	std::unordered_map<uint32_t, std::vector<RouteSpan>> bridges; ///< Bridges for tile and direction.
	std::unordered_map<uint32_t, std::optional<RouteSpan>> tunnels; ///< Tunnels for tile and direction.
	std::unordered_map<uint32_t, bool> taken; ///< Tiles where other parts of the line will be, and whether a bridge can pass over them.
	std::vector<TileArea> taken_tunnels; ///< The tunnels of these.
	const OwnTrack *own = nullptr; ///< The track that is there already, if it can be used.
	TrackUse use = TrackUse::None; ///< Which of it can be used.
	uint32_t reuse_percent = 100; ///< How expensive it seems.
	std::unordered_map<uint32_t, Trackdir> fresh; ///< New track of the way there, which the way back can use: the direction for it.
	std::unordered_map<uint32_t, RouteSpan> fresh_spans; ///< The same for bridges and tunnels.
	std::set<std::pair<TileIndex, Trackdir>> forbidden; ///< Track that can not be reused in this direction.
	std::unordered_set<uint32_t> banned; ///< Other track that can not be crossed.
	RouteCrossings crossings = RouteCrossings::Automatic; ///< How to cross other track.
	std::unordered_map<uint32_t, bool> waiting; ///< Whether trains wait on some track.
	std::unordered_set<uint32_t> room; ///< Tiles to keep free for more platforms, if possible.
	std::unordered_set<uint32_t> beside; ///< Tiles near the other track. Empty if that does not matter.

	bool IsFree(TileIndex tile) const;
	bool CanCross(TileIndex tile, Track track);
};

/** A signal of a new line. */
struct RouteSignal {
	uint32_t cell; ///< The tile.
	Trackdir trackdir; ///< The trains it is for.
	bool one_way = true; ///< Whether trains can't pass it from behind.
	bool on_old_track = false; ///< Whether it is on track that was there before.
};

/** The track of a new line. */
struct PlannedTrack {
	RailType railtype = INVALID_RAILTYPE; ///< Type of the track.
	std::vector<RoutePiece> pieces; ///< Everything between the platforms.
	std::vector<BridgeType> bridges; ///< The type of bridge for each piece, only used for bridges.
	std::vector<RouteSignal> signals; ///< Path signals.
	std::vector<std::pair<TileIndex, Trackdir>> old_signals; ///< Signals to remove, because trains would wait there in the way of others.
	std::vector<TileIndex> shared; ///< Track in both directions that this line is connected to. Trains there have to know of each other.
	size_t first = 0; ///< Number of pieces of the way there; the others are the way back. All of them if there is only one track.
};

/** Which tracks a line has. */
enum class RouteTracks : uint8_t {
	One, ///< One track for a single train.
	Passing, ///< One track with places where trains can pass each other.
	Two, ///< A track for each direction.
	Automatic, ///< The cheapest of these that is enough for the trains.
	End,
};

/** Which stations a line uses. */
enum class RouteStations : uint8_t {
	Existing, ///< The platforms that are there, or whatever works.
	Extend, ///< New platforms beside those that are there.
	New, ///< New stations.
};

/** Which depot the trains of a line use. */
enum class RouteDepot : uint8_t {
	Automatic, ///< Whatever is best.
	New, ///< Only a new one.
	Existing, ///< One that is there, if the trains come along it.
};

/** The station at one end of a line with two tracks. */
struct RouteEndStation {
	RailDesignType type = RailDesignType::End; ///< The layout, or #RailDesignType::End for what fits best.
	uint8_t platforms = 0; ///< Number of platforms, or 0 for what the trains need.

	/** Whether the player wants a new station of a certain kind. */
	bool IsChosen() const { return this->type != RailDesignType::End; }
	bool operator==(const RouteEndStation &) const = default;
};

/** Choices for a line that most players never need. */
struct RouteOptions {
	uint8_t signals = 0; ///< Distance between signals in tiles, or 0 for the length of a train.
	uint8_t passing = 0; ///< Number of passing places of a line with one track, or 0 for what the trains need.
	uint8_t platforms = 0; ///< Number of platforms of new stations of a line with two tracks, or 0 for what the trains need.
	RouteStations stations = RouteStations::Existing; ///< The stations.
	RouteCrossings crossings = RouteCrossings::Automatic; ///< Where it meets other track.
	RouteDepot depot = RouteDepot::Automatic; ///< The depot.
	RouteEndStation ends[2]{}; ///< The stations where trains load and unload.
	uint8_t length = 0; ///< Length of the platforms of new stations of a line with two tracks, or 0 for what fits.

	/** Whether the player wants a certain station somewhere. */
	bool HasChosenEnd() const { return this->ends[0].IsChosen() || this->ends[1].IsChosen(); }

	bool operator==(const RouteOptions &) const = default;
};

/** What kind of line the player wants. */
struct RouteLayout {
	RouteTracks tracks = RouteTracks::One; ///< The tracks.
	uint8_t trains = 0; ///< Number of trains, or 0 for the most profitable.
	RouteOptions options{}; ///< Everything else.

	bool operator==(const RouteLayout &) const = default;
};

/** A new line with its train. */
struct RoutePlan {
	PlannedTrack track; ///< The track.
	std::vector<TrainPlan> trains; ///< The train for each possible cargo, best first. The price includes everything.
	uint32_t length = 0; ///< Length in 1/100 of a tile.
	RouteTracks tracks = RouteTracks::One; ///< Which tracks it has.
	uint8_t passing = 0; ///< Number of places where trains can pass each other.
	uint busy = 0; ///< How much of the time trains need the track they share, in percent; more than 100 is possible.

	static constexpr uint BUSY = 80; ///< From here on trains often wait for each other.
};

bool CanUseDepot(std::span<const RoutePiece> pieces, size_t index, DiagDirection dir);

/** Plans a new line between two places, in small steps. */
class RoutePlanner {
public:
	static constexpr size_t MAX_PLATFORMS = 12; ///< Number of possible platforms for each place.
	static constexpr uint8_t LENGTH = 5; ///< Wanted length of platforms.
	static constexpr uint8_t MIN_LENGTH = 3; ///< Shortest useful platform.
	static constexpr uint8_t MAX_HEAD_TRACKS = 4; ///< Highest number of platforms.
	static constexpr uint MAX_PASSING = 6; ///< Highest number of passing places.

	void Start(TileIndex from, TileIndex to, RouteWeights weights, std::vector<uint32_t> pins = {}, RouteLayout layout = {});
	void Change(RouteWeights weights, std::vector<uint32_t> pins, RouteLayout layout = {});
	bool Step(std::chrono::microseconds time);
	std::optional<PlannedStop> FindRoom(size_t index, const RouteEndStation &end, uint8_t length);
	static TileIndex FindPlace(TileIndex tile, bool load);
	static std::map<TileIndex, bool> GetMatchingPlaces(TileIndex from);

	/** Get the plan, if there is one. */
	const std::optional<RoutePlan> &GetPlan() const { return this->plan; }
	/** Get the trains that are possible, to change them. Only when there is a plan. */
	const TrainPlanner &GetTrains() const { return *this->trains; }
	/** Get why there is no plan. */
	StringID GetProblem() const { return this->problem; }

	/** Whether there is track of the player that could be used, but too many trains are on it. */
	bool IsOwnTrackBusy() const { return this->own_busy; }

private:
	/** Something the player can choose. */
	struct Place {
		IndustryID industry = IndustryID::Invalid(); ///< The industry, if it is one.
		TownID town = TownID::Invalid(); ///< The town, if it is one.
		TileArea area; ///< Where it is.
		CargoTypes cargoes{}; ///< What is produced or accepted.
	};

	/** The searches for a line with two tracks. */
	enum class Stage : uint8_t {
		Single, ///< There is only one track.
		Heads, ///< Look for the best stations.
		There, ///< The way there.
		Back, ///< The way back, beside it where that is good.
		BackFirst, ///< The way back, when it was shut in by the way there.
		ThereLast, ///< The way there, beside that.
		BranchThere, ///< The way there of a single track that is connected to a line with two.
		BranchBack, ///< The way back of it.
		Passing, ///< The way back of a single track, apart from it where trains pass each other.
	};

	static constexpr uint MAX_TRIES = 3; ///< How many pairs of stations are tried.

	Place places[2]; ///< Where to load and unload.
	CargoTypes cargoes{}; ///< What can be carried.
	RouteWeights weights; ///< What is important.
	std::vector<uint32_t> pins; ///< Where the line has to go through.
	RailType railtype = INVALID_RAILTYPE; ///< Type of the track.
	std::unique_ptr<GameRouteLand> land; ///< The land.
	std::vector<PlannedStop> platforms[2]; ///< Possible platforms.
	std::unique_ptr<RouteSearch> search; ///< The search, while it is going on.
	RouteLayout layout; ///< The kind of line it is looking for now.
	RouteLayout wanted; ///< What the player wants.
	std::optional<RoutePlan> one_track; ///< The best line with one track, while looking for one with two.
	bool can_reuse = false; ///< Whether a line with one track could use old track.
	std::unique_ptr<TrainPlanner> one_track_trains; ///< The trains for it.
	StringID one_track_problem{}; ///< Why there is none.
	Stage stage = Stage::Single; ///< What the search is for.
	std::vector<PlannedStop> heads[2]; ///< Possible stations for a line with two tracks.
	PlannedStop stops[2]; ///< The stations that are used.
	std::unique_ptr<OwnTrack> own; ///< The track that is there already.
	bool no_reuse = false; ///< Whether it did not work with that.
	TileIndex blocked = INVALID_TILE; ///< Where the last line crossed other track at a bad place.
	std::set<std::pair<TileIndex, Trackdir>> wrong_way[2]; ///< For the way there and the way back: track on which it would meet the trains of its own station that go the other way.
	bool turned_back = false; ///< Whether the last line did that.
	uint crossings = 0; ///< How often that happened.
	std::set<TileIndex> bad_extensions; ///< New platforms from which other trains would not reach their depot.
	bool bypassed = false; ///< Whether the last line had one of these.
	bool try_branch = false; ///< Whether to try more platforms at a station when this does not work.
	bool try_heads = false; ///< Whether to try new stations that are connected to the old track after that.
	bool own_busy = false; ///< Whether that was because of the trains there.
	std::vector<PlannedStop> choices[2]; ///< The stations the search can choose from.
	std::vector<RouteEnd> ends[2]; ///< The ends of these.
	std::vector<size_t> end_choices[2]; ///< To which of #choices each of #ends belongs.
	/** A line with one track, as it is without passing places. */
	struct SingleLine {
		RoutePlan plan; ///< What to build.
		PlannedLine line; ///< The line for the trains.
		RouteResult way; ///< The way there.
		RouteEnd from; ///< Where it begins.
		RouteEnd to; ///< Where it ends.
		std::vector<uint32_t> positions; ///< Where each piece begins and the last one ends, in 1/100 of a tile.
	};
	std::optional<SingleLine> single_line; ///< The last one, if it does not use anything that is there.
	std::vector<std::pair<uint, uint>> passing_unrated; ///< The same for those that are possible, before it is known how good they are.
	std::vector<std::pair<RoutePlan, std::pair<uint, uint>>> passing_rated; ///< The good ones, with what they would be like.
	std::vector<std::pair<uint, uint>> passing_choices; ///< Number of passing places and distance from the stations that are still to be tried, the best last.

	std::vector<TrackUser> users; ///< The trains that use a part of the line already.
	uint32_t single_cost = 0; ///< How good the line without a connection to one with two tracks was.
	std::pair<size_t, size_t> used_ends; ///< Which of #ends were chosen by the first search.
	uint8_t head_tracks = 0; ///< Number of platforms of #heads.
	uint tries = 0; ///< How many pairs of stations were tried.
	RouteResult lines[2]; ///< The way there and the way back.
	PlannedLine line; ///< The line for the train planner.
	size_t attempt = 0; ///< Which of the searches it is; see #CHEAP_WEIGHTS.
	std::optional<RoutePlan> plan; ///< The result.
	std::unique_ptr<TrainPlanner> trains; ///< The possible trains.
	StringID problem{}; ///< Why there is no result.

	static Place GetPlace(TileIndex tile, bool load);
	bool ChooseRailType();
	void FindPlatforms(size_t index);
	void FindHeads(size_t index);
	bool StartHeads(uint8_t tracks);
	uint8_t GetFirstHeadTracks() const;
	void StartTrack(Stage stage);
	bool NextStage(RouteStatus status);
	void FinishTwo();
	bool ChooseTrains();
	void AddLine(RoutePlan &result, const RouteResult &found, std::vector<WayPiece> *there, std::vector<WayPiece> *back);
	void AddSignals(PlannedTrack &track, std::span<const RoutePiece> pieces, const std::set<uint32_t> &avoid);
	void StartSearch(RouteWeights weights);
	void Begin();
	RailType GetExistingRailType() const;
	std::vector<PlannedStop> FindExisting(size_t index, TrackUse use) const;
	std::vector<PlannedStop> FindExtensions(size_t index, TrackUse use) const;
	void ChooseStations(TrackUse use);
	std::vector<RouteEnd> GetEnds(const PlannedStop &stop, bool arrive) const;
	void SetEnds(size_t index);
	void SetRoom();
	uint GetRoomRows() const;
	bool StartBranch();
	bool ContinueSearch(std::chrono::microseconds time);
	void StartSingle();
	bool BypassesDepot(std::span<const RouteResult> ways);
	bool FindTurnBack();
	bool NeedsMoreTracks();
	bool StartPassing();
	void RatePassing();
	void ChoosePassing();
	bool NextPassing();
	void FinishPassing(const RouteResult &back);
	std::vector<std::pair<uint32_t, uint32_t>> GetPassingZones(uint number, uint margin) const;
	void SetPassingSections(const std::vector<std::pair<uint32_t, uint32_t>> &places);
	void Restart();
	bool StartTwoTracks();
	void ChooseTracks();
	bool IsBetterPassing(const RoutePlan &before, const RoutePlan &now) const;
	bool StopReuse();
	void StartBranchBack();
	bool CanLeaveStation(const PlannedStop &stop, const RouteResult &way) const;
	TileIndex FindBlockedCrossing(const RouteResult &way) const;
	bool AvoidCrossing();
	void FinishShared(PlannedTrack &track, const RouteResult &found);
	std::set<TileIndex> GetSharedTiles(std::span<const RouteResult> ways) const;
	bool IsOnlyCheap() const { return this->weights.cheapest > 0 && this->weights.shortest == 0 && this->weights.fastest == 0; }
	void Finish();
	PlannedDepot FindDepot(std::span<const RoutePiece> all, std::span<const RoutePiece> pieces, const std::set<TileIndex> &used, bool one_way, bool only_exit = false, bool straight = true) const;
	TileIndex FindPassedDepot(std::span<const RouteResult> ways) const;
	PlanStyle GetStyle() const;
};

CommandCost CheckPlannedTrack(const PlannedTrack &track);
bool IsPlannedTrackBuilt(const PlannedTrack &track);
bool ArePlannedSignalsBuilt(const PlannedTrack &track);

std::vector<TileIndex> GetStationRoom(const TileArea &platforms, Axis axis, uint rows);
void ConsoleFindRoute(TileIndex from, TileIndex to, RouteWeights weights);

#endif /* ROUTE_PLANNER_H */
