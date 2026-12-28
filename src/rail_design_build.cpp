/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

/**
 * @file rail_design_build.cpp Building ready-made layouts.
 *
 * This is done with the same commands a player would use, instead of a command
 * for the complete layout. That way it also works on servers that do not know
 * about ready-made layouts.
 */

#include "stdafx.h"
#include "command_func.h"
#include "company_base.h"
#include "company_func.h"
#include "error.h"
#include "gui.h"
#include "landscape.h"
#include "network/network.h"
#include "newgrf_station.h"
#include "openttd.h"
#include "rail.h"
#include "rail_cmd.h"
#include "rail_design_build.h"
#include "rail_map.h"
#include "settings_type.h"
#include "signal_func.h"
#include "sound_func.h"
#include "station_cmd.h"
#include "strings_func.h"
#include "texteff.hpp"
#include "tile_map.h"
#include "timer/timer.h"
#include "timer/timer_game_calendar.h"
#include "timer/timer_window.h"
#include "track_func.h"

#include "table/strings.h"

#include "safeguards.h"

/** One of the commands to build a layout. */
struct RailDesignStep {
	std::function<bool()> build; ///< Gives the command.
	TileIndex tile = INVALID_TILE; ///< When valid, there has to be a track here first.
	Track track = Track::Invalid; ///< The track that has to be there.
};

/** The commands that still have to be sent to the server. */
static std::deque<RailDesignStep> _steps;
static CompanyID _steps_company = CompanyID::Invalid(); ///< The company that builds.
static uint _steps_waited = 0; ///< How long we have been waiting for a track to appear.

static constexpr std::chrono::milliseconds STEP_INTERVAL{60}; ///< Time between commands; servers do not accept many at once.
static constexpr uint MAX_STEPS_WAITED = 250; ///< Give up after 15 seconds.

/**
 * Check whether a tile is suitable, and find the tracks that are there already.
 * @param tile The tile.
 * @param railtype The type of rail to be built.
 * @param t What is to be built.
 * @param[out] existing The tracks that do not have to be built.
 * @return Success or an error.
 */
static CommandCost CheckRailDesignTile(TileIndex tile, RailType railtype, const RailDesignTile &t, TrackBits &existing)
{
	existing = {};
	if (!IsTileFlat(tile)) return CommandCost(STR_ERROR_FLAT_LAND_REQUIRED);

	if (IsTileType(tile, TileType::Railway)) {
		CommandCost ret = CheckTileOwnership(tile);
		if (ret.Failed()) return ret;

		/* Lines the player has built already can be extended. */
		if (!IsPlainRail(tile) || t.platform || t.depot != DiagDirection::Invalid || GetRailType(tile) != railtype) {
			return CommandCost(STR_ERROR_MUST_REMOVE_RAILROAD_TRACK);
		}
		if (HasSignals(tile)) return CommandCost(STR_ERROR_MUST_REMOVE_SIGNALS_FIRST);
		existing = GetTrackBits(tile);
		if ((existing | t.tracks) != t.tracks) return CommandCost(STR_ERROR_MUST_REMOVE_RAILROAD_TRACK);
	} else if (IsTileType(tile, TileType::Road)) {
		/* Only a plain level crossing is possible. */
		if (t.platform || !t.signals.empty() || t.tracks.Count() != 1) return CommandCost(STR_ERROR_MUST_REMOVE_ROAD_FIRST);
	}
	return CommandCost();
}

/** Get the area of the station, relative to the northern corner of the layout. */
static std::optional<Rect> GetStationArea(const RailDesign &design)
{
	std::optional<Rect> area;
	for (const RailDesignTile &t : design.tiles) {
		if (!t.platform) continue;
		if (!area.has_value()) area = Rect{t.x, t.y, t.x, t.y};
		area->left = std::min(area->left, t.x);
		area->top = std::min(area->top, t.y);
		area->right = std::max(area->right, t.x);
		area->bottom = std::max(area->bottom, t.y);
	}
	return area;
}

/** Arguments for building the station. */
struct RailDesignStation {
	TileIndex tile; ///< Northern corner.
	Axis axis; ///< Direction of the platforms.
	uint8_t tracks; ///< Number of platforms.
	uint8_t length; ///< Length of the platforms.
};

static RailDesignStation GetStationArguments(TileIndex tile, const RailDesignSpec &spec, const Rect &area)
{
	Axis axis = spec.rotation % 2 == 0 ? Axis::X : Axis::Y;
	uint8_t w = area.right - area.left + 1;
	uint8_t h = area.bottom - area.top + 1;
	return {TileAddXY(tile, area.left, area.top), axis, axis == Axis::X ? h : w, axis == Axis::X ? w : h};
}

/**
 * Check whether the local company can build the layout, without doing so.
 * @param tile Northern corner of the layout.
 * @param railtype Type of the rails.
 * @param spec The layout.
 * @return The total cost, or the reason why it is not possible.
 */
CommandCost CheckRailDesign(TileIndex tile, RailType railtype, const RailDesignSpec &spec)
{
	if (!spec.IsValid() || !ValParamRailType(railtype) || !IsValidTile(tile)) return CMD_ERROR;

	const RailDesign design = GetRailDesign(spec);
	if (TileAddWrap(tile, design.width - 1, design.height - 1) == INVALID_TILE) return CommandCost(STR_ERROR_TOO_CLOSE_TO_EDGE_OF_MAP);

	CommandCost total(ExpensesType::Construction);
	DoCommandFlags flags{DoCommandFlag::Auto, DoCommandFlag::NoWater};

	for (const RailDesignTile &t : design.tiles) {
		TileIndex cur = TileAddXY(tile, t.x, t.y);
		TrackBits existing;
		CommandCost ret = CheckRailDesignTile(cur, railtype, t, existing);
		if (ret.Failed()) return ret;
		if (t.platform) continue;

		if (t.depot != DiagDirection::Invalid) {
			ret = Command<Commands::BuildRailDepot>::Do(flags, cur, railtype, t.depot);
			if (ret.Failed()) return ret;
			total.AddCost(ret.GetCost());
			continue;
		}

		bool first = true;
		for (Track track : t.tracks) {
			if (existing.Test(track)) continue;
			ret = Command<Commands::BuildRail>::Do(flags, cur, railtype, track, false);
			if (ret.Failed()) return ret;
			/* The land only has to be cleared once. */
			total.AddCost(first ? ret.GetCost() : RailBuildCost(railtype));
			first = false;
		}
		total.AddCost(_price[Price::BuildSignals] * static_cast<int>(t.signals.size()));
	}

	if (auto area = GetStationArea(design); area.has_value()) {
		RailDesignStation st = GetStationArguments(tile, spec, *area);
		CommandCost ret = Command<Commands::BuildRailStation>::Do(flags, st.tile, railtype, st.axis, st.tracks, st.length, STAT_CLASS_DFLT, 0, NEW_STATION, true);
		if (ret.Failed()) return ret;
		total.AddCost(ret.GetCost());
	}

	if (total.GetCost() > GetAvailableMoneyForCommand()) {
		return CommandCostWithParam(STR_ERROR_NOT_ENOUGH_CASH_REQUIRES_CURRENCY, total.GetCost());
	}
	return total;
}

/**
 * Count the entrances and exits of a layout that line up with existing track of the local company.
 * @param tile Northern corner of the layout.
 * @param design The layout.
 * @return The number of connections, or \c std::nullopt when trains would run into the back of a one-way signal.
 */
static std::optional<uint> CountConnections(TileIndex tile, const RailDesign &design)
{
	uint connections = 0;
	for (const RailDesignPort &port : design.ports) {
		TileIndex outside = TileAddWrap(tile, port.x, port.y);
		if (outside != INVALID_TILE) outside = AddTileIndexDiffCWrap(outside, TileIndexDiffCByDiagDir(port.side));
		if (outside == INVALID_TILE || !IsPlainRailTile(outside) || !IsTileOwner(outside, _local_company)) continue;

		bool connected = false;
		for (Trackdir leaving : DiagdirReachesTrackdirs(port.side)) {
			Track track = TrackdirToTrack(leaving);
			if (!HasTrack(outside, track)) continue;
			connected = true;

			if (!HasSignalOnTrack(outside, track) || !IsOnewaySignal(outside, track)) continue;
			if (port.exit && !HasSignalOnTrackdir(outside, leaving)) return std::nullopt;
			if (port.entrance && !HasSignalOnTrackdir(outside, ReverseTrackdir(leaving))) return std::nullopt;
		}
		if (connected) connections++;
	}
	return connections;
}

/**
 * Move a layout by a few tiles when it then connects to more of the existing track. It is
 * easy to be one tile off, especially on a small screen.
 * @param tile Northern corner of the layout, as chosen by the player.
 * @param railtype Type of the rails.
 * @param spec The layout.
 * @return The northern corner to use.
 */
static TileIndex SnapRailDesign(TileIndex tile, RailType railtype, const RailDesignSpec &spec)
{
	static constexpr int MAX_DISTANCE = 2; ///< In tiles, for both directions.

	const RailDesign design = GetRailDesign(spec);
	TileIndex best = tile;
	uint best_connections = CheckRailDesign(tile, railtype, spec).Succeeded() ? CountConnections(tile, design).value_or(0) : 0;
	int best_distance = 0;

	for (int dx = -MAX_DISTANCE; dx <= MAX_DISTANCE; dx++) {
		for (int dy = -MAX_DISTANCE; dy <= MAX_DISTANCE; dy++) {
			TileIndex cur = TileAddWrap(tile, dx, dy);
			if (cur == INVALID_TILE) continue;

			uint connections = CountConnections(cur, design).value_or(0);
			int distance = abs(dx) + abs(dy);
			if (connections == 0 || connections < best_connections) continue;
			if (connections == best_connections && distance >= best_distance) continue;
			if (CheckRailDesign(cur, railtype, spec).Failed()) continue;

			best = cur;
			best_connections = connections;
			best_distance = distance;
		}
	}
	return best;
}

/** Collect all commands for a layout, in the order in which they have to be given. */
static std::deque<RailDesignStep> GetSteps(TileIndex tile, RailType railtype, const RailDesignSpec &spec)
{
	static constexpr StringID ERR = STR_ERROR_CAN_T_BUILD_RAIL_DESIGN;
	SignalVariant sigvar = TimerGameCalendar::year < _settings_client.gui.semaphore_build_before ? SignalVariant::Semaphore : SignalVariant::Electric;

	const RailDesign design = GetRailDesign(spec);
	std::deque<RailDesignStep> steps;

	/* The station is the most likely to be refused by a server, so begin with it. */
	if (auto area = GetStationArea(design); area.has_value()) {
		RailDesignStation st = GetStationArguments(tile, spec, *area);
		steps.push_back({[=]() { return Command<Commands::BuildRailStation>::Post(ERR, st.tile, railtype, st.axis, st.tracks, st.length, STAT_CLASS_DFLT, 0, NEW_STATION, true); }});
	}
	for (const RailDesignTile &t : design.tiles) {
		if (t.platform) continue;
		TileIndex cur = TileAddXY(tile, t.x, t.y);
		if (t.depot != DiagDirection::Invalid) {
			steps.push_back({[=, dir = t.depot]() { return Command<Commands::BuildRailDepot>::Post(ERR, cur, railtype, dir); }});
			continue;
		}
		for (Track track : t.tracks) {
			if (IsPlainRailTile(cur) && HasTrack(cur, track)) continue;
			steps.push_back({[=]() { return Command<Commands::BuildRail>::Post(ERR, cur, railtype, track, false); }});
		}
	}
	for (const RailDesignTile &t : design.tiles) {
		TileIndex cur = TileAddXY(tile, t.x, t.y);
		for (const RailDesignTile::Signal &s : t.signals) {
			Track track = TrackdirToTrack(s.trackdir);
			steps.push_back({[=, type = s.type, side = SignalAlongTrackdir(s.trackdir)]() {
				return Command<Commands::BuildSignal>::Post(ERR, cur, track, type, sigvar, false, false, false, SignalType::Path, SignalType::PathOneWay, 0, side);
			}, cur, track});
		}
	}
	return steps;
}

/**
 * Build a ready-made layout, connected to track that is already there if that is close.
 * @param tile Northern corner of the layout.
 * @param railtype Type of the rails.
 * @param spec The layout.
 */
void BuildRailDesign(TileIndex tile, RailType railtype, const RailDesignSpec &spec)
{
	if (spec.IsValid() && ValParamRailType(railtype)) tile = SnapRailDesign(tile, railtype, spec);

	int x = TileX(tile) * TILE_SIZE;
	int y = TileY(tile) * TILE_SIZE;

	CommandCost cost = CheckRailDesign(tile, railtype, spec);
	if (cost.Failed()) {
		ShowErrorMessage(GetEncodedString(STR_ERROR_CAN_T_BUILD_RAIL_DESIGN), x, y, cost);
		return;
	}
	if (_shift_pressed) {
		ShowEstimatedCostOrIncome(cost.GetCost(), x, y);
		return;
	}

	std::deque<RailDesignStep> steps = GetSteps(tile, railtype, spec);
	if (_networking) {
		if (_steps_company != _local_company) _steps.clear();
		_steps_company = _local_company;
		_steps_waited = 0;
		std::ranges::move(steps, std::back_inserter(_steps));
		return;
	}

	Money before = Company::Get(_local_company)->money;
	_hide_command_cost = true;
	for (const RailDesignStep &step : steps) {
		if (!step.build()) break;
	}
	_hide_command_cost = false;

	if (_settings_client.sound.confirm) SndPlayTileFx(SND_20_CONSTRUCTION_RAIL, tile);
	ShowCostOrIncomeAnimation(x, y, GetSlopePixelZ(x, y), before - Company::Get(_local_company)->money);
}

/** Send the commands to the server one by one. */
static const IntervalTimer<TimerWindow> _rail_design_timer = {STEP_INTERVAL, [](auto) {
	if (_steps.empty()) return;
	if (!_networking || _game_mode != GameMode::Normal || _local_company != _steps_company) {
		_steps.clear();
		return;
	}

	const RailDesignStep &step = _steps.front();
	if (step.tile != INVALID_TILE && !(IsPlainRailTile(step.tile) && HasTrack(step.tile, step.track))) {
		/* The server did not tell us yet that the track has been built. */
		if (++_steps_waited < MAX_STEPS_WAITED) return;
		_steps.clear();
		return;
	}

	_steps_waited = 0;
	bool success = step.build();
	if (success) {
		_steps.pop_front();
	} else {
		_steps.clear();
	}
}};
