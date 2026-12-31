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
#include "bridge.h"
#include "command_func.h"
#include "console_func.h"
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
#include "road_map.h"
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
#include "tunnelbridge_cmd.h"
#include "tunnelbridge_map.h"
#include "station_map.h"
#include "core/backup_type.hpp"

#include "table/strings.h"

#include "safeguards.h"

/** Whether the server has built the track that is needed for this. */
bool RailDesignStep::IsPossible() const
{
	return this->tile == INVALID_TILE || (IsPlainRailTile(this->tile) && HasTrack(this->tile, this->track));
}

/**
 * Choose a bridge for trains.
 * @param length Number of tiles between its ends.
 * @param speed Faster than this is of no use.
 * @return The cheapest of the fastest bridges, if there is any.
 */
std::optional<BridgeType> GetRailBridgeType(uint length, uint speed)
{
	std::optional<BridgeType> best;
	auto is_better = [speed](const BridgeSpec *a, const BridgeSpec *b) {
		uint speed_a = std::min<uint>(a->speed, speed), speed_b = std::min<uint>(b->speed, speed);
		return speed_a != speed_b ? speed_a > speed_b : a->price < b->price;
	};
	for (BridgeType type = 0; type < MAX_BRIDGES; type++) {
		if (CheckBridgeAvailability(type, length).Failed()) continue;
		if (!best.has_value() || is_better(GetBridgeSpec(type), GetBridgeSpec(*best))) best = type;
	}
	return best;
}

/** Trains are slow in front of a station, as there are bends and platforms. */
static constexpr uint STATION_BRIDGE_SPEED = 100;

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
		if (!IsPlainRail(tile) || t.platform || t.bridge != DiagDirection::Invalid || t.depot != DiagDirection::Invalid || GetRailType(tile) != railtype) {
			return CommandCost(STR_ERROR_MUST_REMOVE_RAILROAD_TRACK);
		}
		if (HasSignals(tile)) return CommandCost(STR_ERROR_MUST_REMOVE_SIGNALS_FIRST);
		existing = GetTrackBits(tile);
		if ((existing | t.tracks) != t.tracks) return CommandCost(STR_ERROR_MUST_REMOVE_RAILROAD_TRACK);
	} else if (IsTileType(tile, TileType::Road)) {
		/* Only a plain level crossing is possible. */
		if (t.platform || t.bridge != DiagDirection::Invalid || !t.signals.empty() || t.tracks.Count() != 1) return CommandCost(STR_ERROR_MUST_REMOVE_ROAD_FIRST);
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
 * @param check_money Whether it is also an error when the company can't pay for it.
 * @return The total cost, or the reason why it is not possible.
 */
CommandCost CheckRailDesign(TileIndex tile, RailType railtype, const RailDesignSpec &spec, bool check_money)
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
		if (t.platform || t.bridge != DiagDirection::Invalid) continue;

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

	for (const RailDesignBridge &b : design.bridges) {
		auto type = GetRailBridgeType(b.GetLength(), STATION_BRIDGE_SPEED);
		if (!type.has_value()) return CMD_ERROR;
		CommandCost ret = Command<Commands::BuildBridge>::Do(flags, TileAddXY(tile, b.x2, b.y2), TileAddXY(tile, b.x1, b.y1), TransportType::Rail, *type, railtype, INVALID_ROADTYPE);
		if (ret.Failed()) return ret;
		total.AddCost(ret.GetCost());
	}

	if (auto area = GetStationArea(design); area.has_value()) {
		RailDesignStation st = GetStationArguments(tile, spec, *area);
		CommandCost ret = Command<Commands::BuildRailStation>::Do(flags, st.tile, railtype, st.axis, st.tracks, st.length, STAT_CLASS_DFLT, 0, NEW_STATION, true);
		if (ret.Failed()) return ret;
		total.AddCost(ret.GetCost());
	}

	if (check_money && total.GetCost() > GetAvailableMoneyForCommand()) {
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
std::deque<RailDesignStep> GetRailDesignSteps(TileIndex tile, RailType railtype, const RailDesignSpec &spec)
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
	for (const RailDesignBridge &b : design.bridges) {
		auto type = GetRailBridgeType(b.GetLength(), STATION_BRIDGE_SPEED);
		if (!type.has_value()) continue;
		steps.push_back({[=]() { return Command<Commands::BuildBridge>::Post(ERR, TileAddXY(tile, b.x2, b.y2), TileAddXY(tile, b.x1, b.y1), TransportType::Rail, *type, railtype, INVALID_ROADTYPE); }});
	}
	for (const RailDesignTile &t : design.tiles) {
		if (t.platform || t.bridge != DiagDirection::Invalid) continue;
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

	std::deque<RailDesignStep> steps = GetRailDesignSteps(tile, railtype, spec);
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
	if (!step.IsPossible()) {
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

/** Whether a tile of a layout is on the map like it was drawn. */
static bool IsRailDesignTileBuilt(TileIndex tile, const RailDesign &design, const RailDesignTile &t)
{
	TileIndex cur = TileAddXY(tile, t.x, t.y);
	if (!IsTileOwner(cur, _local_company)) return false;
	if (t.platform) return IsRailStationTile(cur) && AxisToTrack(GetRailStationAxis(cur)) == *t.tracks.GetNthSetBit(0);
	if (t.depot != DiagDirection::Invalid) return IsRailDepotTile(cur) && GetRailDepotDirection(cur) == t.depot;
	if (t.bridge != DiagDirection::Invalid) {
		const RailDesignTile *other = design.FindNext(t, t.bridge);
		return other != nullptr && IsBridgeTile(cur) && GetOtherBridgeEnd(cur) == TileAddXY(tile, other->x, other->y);
	}
	if (IsLevelCrossingTile(cur)) return t.signals.empty() && t.tracks == TrackBits{GetCrossingRailTrack(cur)};
	if (!IsPlainRailTile(cur) || !GetTrackBits(cur).All(t.tracks)) return false;
	return std::ranges::all_of(t.signals, [cur](const RailDesignTile::Signal &s) {
		return HasSignalOnTrackdir(cur, s.trackdir) && GetSignalType(cur, TrackdirToTrack(s.trackdir)) == s.type;
	});
}

/**
 * For testing: build each layout in each orientation wherever there is room, and compare it with what was drawn.
 * @param railtype Type of the tracks.
 * @param length Length of the platforms.
 */
void TestRailDesigns(RailType railtype, uint8_t length)
{
	if (_networking || !Company::IsValidID(CompanyID::Begin())) return;
	AutoRestoreBackup local_company(_local_company, CompanyID::Begin());
	AutoRestoreBackup cur_company(_current_company, CompanyID::Begin());
	for (uint8_t type = 0; type < to_underlying(RailDesignType::End); type++) {
		TileIndex last = INVALID_TILE;
		uint found = 0, good = 0, wrong_tiles = 0, wrong_price = 0;
		for (uint8_t orientation = 0; orientation < 8; orientation++) {
			const RailDesignSpec spec{static_cast<RailDesignType>(type), 3, length, static_cast<uint8_t>(orientation % 4), orientation >= 4};
			for (TileIndex tile : Map::Iterate()) {
				CommandCost cost = CheckRailDesign(tile, railtype, spec, false);
				if (cost.Failed()) continue;
				found++;
				last = tile;
				Money before = Company::Get(_local_company)->money;
				_hide_command_cost = true;
				for (const RailDesignStep &step : GetRailDesignSteps(tile, railtype, spec)) {
					if (!step.build()) break;
				}
				_hide_command_cost = false;
				const RailDesign design = GetRailDesign(spec);
				uint wrong = static_cast<uint>(std::ranges::count_if(design.tiles, [&](const RailDesignTile &t) { return !IsRailDesignTileBuilt(tile, design, t); }));
				if (wrong == 0) good++;
				wrong_tiles += wrong;
				for (const RailDesignTile &t : design.tiles) {
					TileIndex cur = TileAddXY(tile, t.x, t.y);
					if (!IsRailDesignTileBuilt(tile, design, t)) IConsolePrint(CC_DEFAULT, "WRONG design {} at {}x{} wanted {} signals {} is {} tracks {}", type, t.x, t.y, t.tracks.base(), t.signals.size(), to_underlying(GetTileType(cur)), IsPlainRailTile(cur) ? GetTrackBits(cur).base() : 0);
				}
				if (Money paid = before - Company::Get(_local_company)->money; paid > cost.GetCost() || paid * 50 < cost.GetCost() * 49) {
					IConsolePrint(CC_DEFAULT, "PRICE design {} said {} paid {}", type, cost.GetCost(), paid);
					wrong_price++;
				}
				break;
			}
		}
		IConsolePrint(CC_DEFAULT, "DESIGN {} found {} good {} wrong tiles {} wrong price {} last at {}x{}", type, found, good, wrong_tiles, wrong_price, last == INVALID_TILE ? 0 : TileX(last), last == INVALID_TILE ? 0 : TileY(last));
	}
}
