/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

/** @file route_planner_gui.cpp Window to plan and build a new railway line. */

#include "stdafx.h"

#include "cargotype.h"
#include "company_base.h"
#include "company_func.h"
#include "core/geometry_func.hpp"
#include "dropdown_func.h"
#include "dropdown_type.h"
#include "gfx_func.h"
#include "gui.h"
#include "map_func.h"
#include "route_planner.h"
#include "route_planner_gui.h"
#include "slider_func.h"
#include "sound_func.h"
#include "station_picker_gui.h"
#include "strings_func.h"
#include "tile_map.h"
#include "tilehighlight_func.h"
#include "timer/timer_game_tick.h"
#include "touch_func.h"
#include "track_func.h"
#include "train_planner_build.h"
#include "viewport_func.h"
#include "window_func.h"
#include "window_gui.h"
#include "zoom_func.h"

#include "widgets/route_planner_widget.h"

#include "table/sprites.h"
#include "table/strings.h"

#include "safeguards.h"

static constexpr uint8_t BAR_MAX = 100; ///< The right end of the bars.
static RouteWeights _route_weights{BAR_MAX / 2, BAR_MAX / 2, BAR_MAX / 2, BAR_MAX / 2, BAR_MAX / 2}; ///< The last choice of the player.

static RouteTracks _route_tracks = RouteTracks::Automatic; ///< The last choice of tracks.
static RouteOptions _route_options; ///< The last choice of everything else.

/** What the player has done so far; it outlives the window when the phone is turned. */
struct RoutePlannerState {
	RoutePlanner planner; ///< Looks for the line.
	TileIndex places[2] = {INVALID_TILE, INVALID_TILE}; ///< Where to load and unload.
	std::optional<RoutePlan> plan; ///< The line that is shown. It stays until there is another one.
	TrainPlan train; ///< The train that is shown, possibly changed by the player.
	StringID problem{}; ///< Why there is no line.
	bool searching = false; ///< Whether it is still looking.
	bool changed = false; ///< Whether the bars were moved since the search began.
	bool building = false; ///< Whether it is being built.
	size_t steps_left = 0; ///< How much still has to be built.
	bool failed = false; ///< Whether it could not be finished, and the player has to choose what to do.
	bool removing = false; ///< Whether it is being removed instead.
	bool search_again = false; ///< Whether to look for another line after removing this one.
	std::vector<TileIndex> pins; ///< Where the line has to go through, in this order.
	std::vector<TileIndex> searched_pins; ///< What it is looking for.
	std::vector<TileIndex> good_pins; ///< The last ones for which there was a line.
	CargoType cargo = INVALID_CARGO; ///< The cargo the player has chosen, if any.
	uint8_t wanted_trains = 0; ///< The number of trains the player has chosen, or 0.
	bool full = false; ///< Whether there is no room for more trains.
	EngineID engine = EngineID::Invalid(); ///< The engine the player has chosen, if any.
	bool show_options = false; ///< Whether the other options are shown instead of the bars.
	bool cannot_bend = false; ///< Whether there was no line through the last pins.
};

/** Whether there is more room beside each other than below each other. */
static bool IsSideways()
{
	return _screen.width > _screen.height;
}

/** Window to plan and build a new railway line. */
struct RoutePlannerWindow : Window, RoutePlannerState {
	static constexpr std::chrono::milliseconds STEP_TIME{6}; ///< How long to search per frame; the game has to go on.
	static constexpr std::chrono::milliseconds LONG_STEP_TIME{14}; ///< The same when the player is waiting for it.
	static constexpr std::chrono::milliseconds PATIENCE{250}; ///< After this time a search that is out of date is given up.

	std::vector<TrainPlan> choices; ///< What is in the open menu.
	std::optional<size_t> moved_pin; ///< The pin that is under the finger.
	std::vector<TileIndex> pins_before; ///< The pins before the finger moved one.
	std::chrono::steady_clock::time_point search_begin; ///< When the search began.
	bool sideways = IsSideways(); ///< Which layout this is.

	RoutePlannerWindow(WindowDesc &desc, RoutePlannerState &&state = {}) : Window(desc), RoutePlannerState(std::move(state))
	{
		this->CreateNestedTree();
		bool chosen = this->places[1] != INVALID_TILE;
		this->GetWidget<NWidgetStacked>(chosen ? WID_RP_HELP_SEL : WID_RP_PLAN_SEL)->SetDisplayedPlane(SZSP_NONE);
		this->GetWidget<NWidgetStacked>(WID_RP_ACTION_SEL)->SetDisplayedPlane(this->failed ? 1 : 0);
		this->GetWidget<NWidgetStacked>(WID_RP_LEFT_SEL)->SetDisplayedPlane(this->show_options ? 1 : 0);
		this->FinishInitNested(ROUTE_PLANNER_NUMBER);
		if (chosen) {
			this->UpdateMap();
			this->UpdateButtons();
		} else if (Company::IsValidID(_local_company)) {
			this->UpdateMap();
			this->Pick();
		} else {
			this->problem = STR_TRAIN_PLANNER_NO_COMPANY;
		}
	}

	void Close([[maybe_unused]] int data = 0) override
	{
		SetViewportPlannedTiles({});
		if (this->failed) KeepFailedLine();
		this->Window::Close();
	}

	/** Let the player touch a place. */
	void Pick()
	{
		SetObjectToPlaceWnd(SPR_CURSOR_MOUSE, PAL_NONE, HT_RECT, this);
	}

	/** Show either what to do or the plan. */
	void ShowPlan(bool plan)
	{
		this->CloseChildWindows(WindowClass::DropdownMenu);
		this->GetWidget<NWidgetStacked>(WID_RP_HELP_SEL)->SetDisplayedPlane(plan ? SZSP_NONE : 0);
		this->GetWidget<NWidgetStacked>(WID_RP_PLAN_SEL)->SetDisplayedPlane(plan ? 0 : SZSP_NONE);
		this->ReInit();
		/* The window with the plan is much larger; its buttons must not end up outside the screen. */
		this->SetDirty();
		this->top = std::max(GetMainViewTop(), std::min(this->top, GetMainViewBottom() - this->height));
		/* Neither at the side, below the large buttons. */
		int right = _screen.width;
		if (const Window *dock = FindWindowById(WindowClass::TouchBar, 0); dock != nullptr && IsSideways()) right = dock->left;
		this->left = std::max(0, std::min(this->left, right - this->width));
		this->SetDirty();
	}

	/** Show the usual buttons, or what to do after a failure. */
	void SetFailed(bool failed)
	{
		this->failed = failed;
		this->GetWidget<NWidgetStacked>(WID_RP_ACTION_SEL)->SetDisplayedPlane(failed ? 1 : 0);
		this->UpdateButtons();
	}

	/** Choose the places from the beginning. */
	void Restart()
	{
		this->places[0] = this->places[1] = INVALID_TILE;
		this->pins.clear();
		this->good_pins.clear();
		this->cannot_bend = false;
		this->cargo = INVALID_CARGO;
		this->wanted_trains = 0;
		this->full = false;
		this->engine = EngineID::Invalid();
		this->plan.reset();
		this->problem = STR_NULL;
		this->searching = this->changed = false;
		this->ShowPlan(false);
		this->UpdateMap();
		this->Pick();
		this->SetDirty();
	}

	/** Look for a line between the places, with new information about the land. */
	void Search()
	{
		this->planner.Start(this->places[0], this->places[1], _route_weights, this->GetPins(), this->GetLayout());
		this->search_begin = std::chrono::steady_clock::now();
		this->searching = true;
		this->changed = false;
		this->UpdateButtons();
	}

	/** Get the kind of line for the search. */
	RouteLayout GetLayout() const
	{
		return {_route_tracks, _route_tracks == RouteTracks::One ? uint8_t{0} : this->wanted_trains, _route_options};
	}

	/** Get the pins for the search. */
	std::vector<uint32_t> GetPins()
	{
		this->searched_pins = this->pins;
		std::vector<uint32_t> cells;
		for (TileIndex tile : this->pins) cells.push_back(tile.base());
		return cells;
	}

	/** Get the piece of the line on a tile, if there is one. */
	std::optional<size_t> GetPieceAt(TileIndex tile) const
	{
		if (!this->plan.has_value()) return std::nullopt;
		const auto &pieces = this->plan->track.pieces;
		/* The way back follows by itself. */
		for (size_t i = 0; i < this->plan->track.first; i++) {
			if (TileArea(TileIndex{pieces[i].cell}, TileIndex{pieces[i].end}).Contains(tile)) return i;
		}
		return std::nullopt;
	}

	/** Get the pin on a tile or next to it; it is drawn larger than a tile. */
	std::optional<size_t> GetPinAt(TileIndex tile) const
	{
		std::optional<size_t> best;
		for (size_t i = 0; i < this->pins.size(); i++) {
			if (DistanceMax(this->pins[i], tile) > 1) continue;
			if (!best.has_value() || DistanceManhattan(this->pins[i], tile) < DistanceManhattan(this->pins[*best], tile)) best = i;
		}
		return best;
	}

	/** Something about the line should be different now. */
	void LineChanged()
	{
		this->changed = true;
		this->full = false;
		this->cannot_bend = false;
		this->CloseChildWindows(WindowClass::DropdownMenu);
		this->UpdateButtons();
	}

	/** The pins are different now. */
	void PinsChanged()
	{
		this->changed = true;
		this->cannot_bend = false;
		this->CloseChildWindows(WindowClass::DropdownMenu);
		this->UpdateMap();
		this->UpdateButtons();
	}

	/** @copydoc Window::IsMapHandle */
	bool IsMapHandle(TileIndex tile) const override
	{
		if (this->building || this->failed || !this->plan.has_value()) return false;
		return this->GetPinAt(tile).has_value() || (this->pins.size() < RouteSearch::MAX_PINS && this->GetPieceAt(tile).has_value());
	}

	/** @copydoc Window::OnMapHandleTap */
	void OnMapHandleTap(TileIndex tile) override
	{
		std::optional<size_t> pin = this->GetPinAt(tile);
		if (!pin.has_value()) return;
		SndClickBeep();
		this->pins.erase(this->pins.begin() + *pin);
		this->PinsChanged();
	}

	/** @copydoc Window::OnMapHandleGrab */
	void OnMapHandleGrab(TileIndex tile) override
	{
		this->pins_before = this->pins;
		this->moved_pin = this->GetPinAt(tile);
		if (this->moved_pin.has_value()) return;
		std::optional<size_t> piece = this->GetPieceAt(tile);
		if (!piece.has_value()) return;
		/* A new pin, between those before and after it on the line. */
		size_t index = std::ranges::count_if(this->pins, [&](TileIndex pin) { return this->GetPieceAt(pin).value_or(0) < *piece; });
		this->pins.insert(this->pins.begin() + index, tile);
		this->moved_pin = index;
		this->PinsChanged();
	}

	/** @copydoc Window::OnMapHandleMove */
	void OnMapHandleMove(TileIndex tile) override
	{
		if (!this->moved_pin.has_value() || this->pins[*this->moved_pin] == tile || !IsInnerTile(tile)) return;
		/* It stays at the last place where a line could be. */
		if (IsTileType(tile, TileType::House) || IsTileType(tile, TileType::Industry) || IsTileType(tile, TileType::Station) || IsTileType(tile, TileType::Object)) return;
		this->pins[*this->moved_pin] = tile;
		this->PinsChanged();
	}

	/** @copydoc Window::OnMapHandleDrop */
	void OnMapHandleDrop(bool keep) override
	{
		if (!this->moved_pin.has_value()) return;
		this->moved_pin.reset();
		if (!keep) this->pins = this->pins_before;
		this->PinsChanged();
	}

	/** Show the line on the map. */
	void UpdateMap()
	{
		std::map<TileIndex, bool> tiles;
		std::map<TileIndex, Track> tracks;
		if (this->plan.has_value()) {
			for (const RoutePiece &piece : this->plan->track.pieces) {
				TileIndex first{piece.cell}, last{piece.end};
				if (piece.kind == RoutePieceKind::Track) {
					tiles[first] = false;
					tracks[first] = TrackdirToTrack(piece.trackdir);
				} else {
					for (TileIndex tile : TileArea(first, last)) tiles[tile] = false;
					tiles[first] = tiles[last] = true;
				}
			}
			for (const PlannedStop *stop : {&this->train.from, &this->train.to}) {
				if (stop->kind == PlannedStop::Kind::Head) {
					for (const RailDesignTile &t : GetRailDesign(stop->design).tiles) {
						TileIndex tile = TileAddXY(stop->design_tile, t.x, t.y);
						tiles[tile] = t.platform || t.tracks.Count() != 1;
						if (!tiles[tile]) tracks[tile] = *t.tracks.begin();
					}
				}
				for (TileIndex tile : GetPlatformArea(*stop)) tiles[tile] = true;
			}
			tiles[this->train.depot.tile] = true;
		} else if (this->places[0] != INVALID_TILE && this->places[1] == INVALID_TILE) {
			tiles = RoutePlanner::GetMatchingPlaces(this->places[0]);
		}
		SetViewportPlannedTiles(std::move(tiles), std::move(tracks), std::vector<TileIndex>(this->pins));
	}

	/** Make the buttons show what is possible. */
	void UpdateButtons()
	{
		auto only = [](uint8_t one, uint8_t other, uint8_t another) { return one > 0 && other == 0 && another == 0; };
		const RouteWeights &w = _route_weights;
		this->SetWidgetLoweredState(WID_RP_SHORTEST, only(w.shortest, w.fastest, w.cheapest));
		this->SetWidgetLoweredState(WID_RP_FASTEST, only(w.fastest, w.shortest, w.cheapest));
		this->SetWidgetLoweredState(WID_RP_CHEAPEST, only(w.cheapest, w.shortest, w.fastest));

		this->SetWidgetLoweredState(WID_RP_OPTIONS, this->show_options);

		bool busy = this->building || this->failed;
		/* Some do not matter for the line. */
		this->SetWidgetsDisabledState(busy || _route_tracks == RouteTracks::One || _route_tracks == RouteTracks::Passing, WID_RP_OPTION_SIGNALS);
		this->SetWidgetDisabledState(WID_RP_OPTION_PASSING, busy || _route_tracks == RouteTracks::One || _route_tracks == RouteTracks::Two);
		this->SetWidgetsDisabledState(busy || _route_weights.reuse == 0, WID_RP_OPTION_STATIONS, WID_RP_OPTION_CROSSINGS, WID_RP_OPTION_DEPOT);
		this->SetWidgetDisabledState(WID_RP_ENDS, busy);
		if (busy) this->CloseChildWindows(WindowClass::TrainPlanner);
		this->SetWidgetDisabledState(WID_RP_OPTIONS_RESET, busy || _route_options == RouteOptions{});
		bool ready = this->plan.has_value() && !busy;
		this->SetWidgetsDisabledState(busy, WID_RP_SHORTEST, WID_RP_FASTEST, WID_RP_CHEAPEST, WID_RP_RESTART, WID_RP_TRACKS);
		/* While searching the trains belong to another line already. */
		bool can_change = ready && !this->searching && !this->changed && !this->moved_pin.has_value();
		this->SetWidgetDisabledState(WID_RP_CARGO_CHANGE, !can_change || this->plan->trains.size() < 2);
		this->SetWidgetDisabledState(WID_RP_ENGINE_CHANGE, !can_change);
		this->SetWidgetDisabledState(WID_RP_LESS, !can_change || this->train.wagons <= 1);
		this->SetWidgetDisabledState(WID_RP_MORE, !can_change || this->train.wagons >= this->train.max_wagons);
		/* These can be touched several times quickly. */
		uint8_t trains = this->wanted_trains > 0 ? this->wanted_trains : this->train.trains;
		bool can_count = ready && _route_tracks != RouteTracks::One;
		this->SetWidgetDisabledState(WID_RP_TRAINS_LESS, !can_count || trains <= 1);
		this->SetWidgetDisabledState(WID_RP_TRAINS_MORE, !can_count || this->full || trains >= 99);
		this->SetWidgetDisabledState(WID_RP_BUILD, !can_change);
		this->SetDirty();
	}

	/** What can be chosen for an option. */
	struct OptionChoice {
		uint8_t value; ///< Its value in #RouteOptions.
		std::string text; ///< What the player sees.
	};

	/** Get the value of an option. */
	static uint8_t GetOption(const RouteOptions &options, WidgetID widget)
	{
		switch (widget) {
			case WID_RP_OPTION_PASSING: return options.passing;
			case WID_RP_OPTION_SIGNALS: return options.signals;
			case WID_RP_OPTION_STATIONS: return to_underlying(options.stations);
			case WID_RP_OPTION_CROSSINGS: return to_underlying(options.crossings);
			case WID_RP_OPTION_DEPOT: return to_underlying(options.depot);
			default: NOT_REACHED();
		}
	}

	/** Change an option. */
	static void SetOption(WidgetID widget, uint8_t value)
	{
		switch (widget) {
			case WID_RP_OPTION_PASSING: _route_options.passing = value; break;
			case WID_RP_OPTION_SIGNALS: _route_options.signals = value; break;
			case WID_RP_OPTION_STATIONS: _route_options.stations = static_cast<RouteStations>(value); break;
			case WID_RP_OPTION_CROSSINGS: _route_options.crossings = static_cast<RouteCrossings>(value); break;
			case WID_RP_OPTION_DEPOT: _route_options.depot = static_cast<RouteDepot>(value); break;
			default: NOT_REACHED();
		}
	}

	/** Get everything that can be chosen for an option, the default first. */
	std::vector<OptionChoice> GetOptionChoices(WidgetID widget) const
	{
		std::vector<OptionChoice> result;
		bool two = this->plan.has_value() && this->plan->tracks == RouteTracks::Two;
		switch (widget) {
			case WID_RP_OPTION_PASSING: {
				uint8_t now = this->plan.has_value() ? this->plan->passing : 0;
				result.emplace_back(0, now > 0 && _route_options.passing == 0 ? GetString(STR_ROUTE_PLANNER_PASSING_AUTOMATIC_NOW, now) : GetString(STR_ROUTE_PLANNER_PASSING_AUTOMATIC));
				for (uint8_t number = 1; number <= RoutePlanner::MAX_PASSING; number++) result.emplace_back(number, GetString(STR_ROUTE_PLANNER_PASSING, number));
				break;
			}

			case WID_RP_OPTION_SIGNALS:
				result.emplace_back(0, two ? GetString(STR_ROUTE_PLANNER_SIGNALS_AUTOMATIC_NOW, std::max(this->train.from.length, this->train.to.length)) : GetString(STR_ROUTE_PLANNER_SIGNALS_AUTOMATIC));
				for (uint8_t tiles : {2, 3, 4, 5, 6, 8, 10, 15, 20}) result.emplace_back(tiles, GetString(STR_ROUTE_PLANNER_SIGNALS, tiles));
				break;

			case WID_RP_OPTION_STATIONS:
				for (RouteStations s : {RouteStations::Existing, RouteStations::Extend, RouteStations::New}) result.emplace_back(to_underlying(s), GetString(STR_ROUTE_PLANNER_STATIONS_EXISTING + to_underlying(s)));
				break;

			case WID_RP_OPTION_CROSSINGS:
				for (RouteCrossings c : {RouteCrossings::Automatic, RouteCrossings::Apart}) result.emplace_back(to_underlying(c), GetString(STR_ROUTE_PLANNER_CROSSINGS_AUTOMATIC + to_underlying(c)));
				break;

			case WID_RP_OPTION_DEPOT:
				for (RouteDepot d : {RouteDepot::Automatic, RouteDepot::New, RouteDepot::Existing}) result.emplace_back(to_underlying(d), GetString(STR_ROUTE_PLANNER_DEPOT_AUTOMATIC + to_underlying(d)));
				break;

			default: NOT_REACHED();
		}
		return result;
	}

	/** Get how many options are not the default. */
	static uint CountChangedOptions()
	{
		uint count = 0;
		for (WidgetID widget = WID_RP_OPTION_PASSING; widget <= WID_RP_OPTION_DEPOT; widget++) count += GetOption(_route_options, widget) != GetOption({}, widget) ? 1 : 0;
		for (const RouteEndStation &end : _route_options.ends) count += end != RouteEndStation{} ? 1 : 0;
		return count + (_route_options.length > 0 ? 1 : 0);
	}

	/** The player has chosen other stations. */
	void StationsChanged()
	{
		/* They are for two tracks. */
		if (_route_options.HasChosenEnd() && _route_tracks != RouteTracks::Two) {
			_route_tracks = RouteTracks::Two;
			this->wanted_trains = 0;
		}
		this->LineChanged();
	}

	/** Get the bar that belongs to a widget. */
	static uint8_t &GetBar(WidgetID widget)
	{
		switch (widget) {
			case WID_RP_BAR_SHORT: return _route_weights.shortest;
			case WID_RP_BAR_FAST: return _route_weights.fastest;
			case WID_RP_BAR_CHEAP: return _route_weights.cheapest;
			case WID_RP_BAR_REUSE: return _route_weights.reuse;
			case WID_RP_BAR_ROOM: return _route_weights.room;
			default: NOT_REACHED();
		}
	}

	void UpdateWidgetSize(WidgetID widget, Dimension &size, const Dimension &padding, [[maybe_unused]] Dimension &fill, [[maybe_unused]] Dimension &resize) override
	{
		switch (widget) {
			case WID_RP_HELP:
				size.width = ScaleGUITrad(250);
				size.height = 2 * GetCharacterHeight(FontSize::Normal) + padding.height;
				break;

			case WID_RP_BAR_SHORT: case WID_RP_BAR_FAST: case WID_RP_BAR_CHEAP: case WID_RP_BAR_REUSE: case WID_RP_BAR_ROOM:
				size.width = std::max<uint>(size.width, ScaleGUITrad(this->sideways ? 100 : 150));
				size.height = std::max(size.height, TouchDp(32));
				break;

			case WID_RP_TITLE: case WID_RP_ENGINE: case WID_RP_WAGONS: case WID_RP_TRAINS:
				/* Names can be long; do not let them decide about the size of the window. */
				size.width = ScaleGUITrad(150);
				size.height = GetCharacterHeight(FontSize::Normal) + padding.height;
				break;

			case WID_RP_DETAILS:
				size.width = ScaleGUITrad(250);
				size.height = 3 * GetCharacterHeight(FontSize::Normal) + padding.height;
				break;

			case WID_RP_OPTION_PASSING: case WID_RP_OPTION_SIGNALS: case WID_RP_OPTION_STATIONS: case WID_RP_OPTION_CROSSINGS: case WID_RP_OPTION_DEPOT:
				for (const OptionChoice &choice : this->GetOptionChoices(widget)) size.width = std::max(size.width, GetStringBoundingBox(choice.text).width + padding.width);
				size.height = std::max(size.height, TouchDp(36));
				break;

			case WID_RP_OPTIONS:
				size.width = std::max(size.width, GetStringBoundingBox(GetString(STR_ROUTE_PLANNER_OPTIONS_CHANGED, 6)).width + padding.width);
				size.height = std::max(size.height, TouchDp(36));
				break;

			case WID_RP_TRACKS:
				for (StringID str = STR_ROUTE_PLANNER_TRACKS_ONE; str <= STR_ROUTE_PLANNER_TRACKS_AUTOMATIC_TWO; str++) size.width = std::max(size.width, GetStringBoundingBox(GetString(str)).width + padding.width);
				size.height = std::max(size.height, TouchDp(36));
				break;

			case WID_RP_LESS: case WID_RP_MORE: case WID_RP_TRAINS_LESS: case WID_RP_TRAINS_MORE:
				size = maxdim(size, {TouchDp(44), TouchDp(36)});
				break;

			case WID_RP_SHORTEST: case WID_RP_FASTEST: case WID_RP_CHEAPEST: case WID_RP_CARGO_CHANGE: case WID_RP_ENGINE_CHANGE: case WID_RP_OPTIONS_RESET: case WID_RP_ENDS:
				size.height = std::max(size.height, TouchDp(36));
				break;

			case WID_RP_RESTART: case WID_RP_BUILD: case WID_RP_AROUND: case WID_RP_KEEP: case WID_RP_REMOVE:
				size.height = std::max(size.height, TouchDp(44));
				break;
		}
	}

	std::string GetWidgetString(WidgetID widget, StringID stringid) const override
	{
		const TrainPlan &p = this->train;
		switch (widget) {
			case WID_RP_TITLE: case WID_RP_ENGINE: case WID_RP_WAGONS: case WID_RP_TRAINS: case WID_RP_TOTAL: case WID_RP_YEARLY:
				if (!this->plan.has_value()) return {};
				break;
			case WID_RP_TRACKS:
				if (_route_tracks != RouteTracks::Automatic) return GetString(STR_ROUTE_PLANNER_TRACKS_ONE + to_underlying(_route_tracks));
				return this->plan.has_value() ? GetString(STR_ROUTE_PLANNER_TRACKS_AUTOMATIC_ONE + to_underlying(this->plan->tracks)) : GetString(STR_ROUTE_PLANNER_TRACKS_AUTOMATIC);
			case WID_RP_ENDS:
				if (!_route_options.HasChosenEnd()) return GetString(STR_ROUTE_PLANNER_ENDS_AUTOMATIC);
				if (_route_options.ends[0].type == _route_options.ends[1].type) return GetString(STR_ROUTE_PLANNER_ENDS_ONE, STR_RAIL_DESIGN_NAME_TERMINUS + to_underlying(_route_options.ends[0].type));
				return GetString(STR_ROUTE_PLANNER_ENDS_CHOSEN);
			case WID_RP_OPTIONS:
				if (this->show_options) return GetString(STR_ROUTE_PLANNER_OPTIONS_BACK);
				if (uint changed = CountChangedOptions(); changed > 0) return GetString(STR_ROUTE_PLANNER_OPTIONS_CHANGED, changed);
				return GetString(STR_ROUTE_PLANNER_OPTIONS);
			case WID_RP_OPTION_PASSING: case WID_RP_OPTION_SIGNALS: case WID_RP_OPTION_STATIONS: case WID_RP_OPTION_CROSSINGS: case WID_RP_OPTION_DEPOT: {
				std::vector<OptionChoice> options = this->GetOptionChoices(widget);
				auto it = std::ranges::find(options, GetOption(_route_options, widget), &OptionChoice::value);
				return it != options.end() ? it->text : std::string{};
			}
			default: return this->Window::GetWidgetString(widget, stringid);
		}
		switch (widget) {
			case WID_RP_TITLE: return GetString(p.both_ways ? STR_TRAIN_PLANNER_ITEM_BOTH_WAYS : STR_TRAIN_PLANNER_ITEM_ONE_WAY, CargoSpec::Get(p.cargo)->name, GetPlannedStopName(p.from), GetPlannedStopName(p.to));
			case WID_RP_ENGINE: return GetString(STR_TRAIN_PLANNER_ENGINE, p.engine);
			case WID_RP_WAGONS: return GetString(STR_TRAIN_PLANNER_WAGONS, p.wagons, p.wagon);
			case WID_RP_TRAINS: return GetString(STR_ROUTE_PLANNER_TRAINS, this->wanted_trains > 0 && _route_tracks != RouteTracks::One ? this->wanted_trains : p.trains, p.max_trains);
			case WID_RP_TOTAL: return GetString(p.price > GetAvailableMoney(_local_company) ? STR_ROUTE_PLANNER_TOTAL_TOO_EXPENSIVE : STR_TRAIN_PLANNER_TOTAL, p.price);
			case WID_RP_YEARLY: return p.yearly < 0 ? GetString(STR_ROUTE_PLANNER_LOSS, -p.yearly) : GetString(STR_TRAIN_PLANNER_YEARLY, p.yearly);
			default: NOT_REACHED();
		}
	}

	/** Whether a search takes so long that the player should know about it. */
	bool IsWaiting() const
	{
		return this->searching && !this->moved_pin.has_value() && std::chrono::steady_clock::now() - this->search_begin > PATIENCE;
	}

	/** Get what to tell about the line. */
	std::string GetDetails() const
	{
		if (this->failed) return GetString(STR_ROUTE_PLANNER_FAILED);
		if (this->building) return GetString(this->removing ? STR_ROUTE_PLANNER_REMOVING : STR_ROUTE_PLANNER_BUILDING, this->steps_left);
		if (!this->plan.has_value()) return GetString(this->problem != STR_NULL ? this->problem : STR_ROUTE_PLANNER_SEARCHING);
		auto count = [this](RoutePieceKind kind) { return std::ranges::count(this->plan->track.pieces, kind, &RoutePiece::kind); };
		std::string extra;
		if (auto bridges = count(RoutePieceKind::Bridge); bridges > 0) extra += GetString(STR_ROUTE_PLANNER_LINE_BRIDGES, bridges);
		if (auto tunnels = count(RoutePieceKind::Tunnel); tunnels > 0) extra += GetString(STR_ROUTE_PLANNER_LINE_TUNNELS, tunnels);
		/* Only the way there, like the length. */
		auto there = std::span(this->plan->track.pieces).first(std::min(this->plan->track.first, this->plan->track.pieces.size()));
		auto reused = std::ranges::count(there, true, &RoutePiece::reused);
		if (reused > 0 || this->train.to.kind == PlannedStop::Kind::Existing || this->train.from.kind == PlannedStop::Kind::Existing) extra += GetString(STR_ROUTE_PLANNER_LINE_REUSED, reused);
		return GetString(STR_ROUTE_PLANNER_LINE, this->plan->length / 100, extra, std::max<uint>(1, this->train.ticks / Ticks::DAY_TICKS)) + "\n" +
			GetString(this->IsWaiting() ? STR_ROUTE_PLANNER_SEARCHING : this->cannot_bend ? STR_ROUTE_PLANNER_CANNOT_BEND : this->plan->busy > RoutePlan::BUSY ? STR_ROUTE_PLANNER_OFTEN_WAIT : reused == 0 && this->planner.IsOwnTrackBusy() ? STR_ROUTE_PLANNER_OWN_BUSY : this->pins.empty() ? STR_ROUTE_PLANNER_BEND : STR_ROUTE_PLANNER_BENT);
	}

	void DrawWidget(const Rect &r, WidgetID widget) const override
	{
		switch (widget) {
			case WID_RP_HELP:
				DrawStringMultiLine(r, GetString(this->problem != STR_NULL ? this->problem : this->places[0] == INVALID_TILE ? STR_ROUTE_PLANNER_PICK_FROM : STR_ROUTE_PLANNER_PICK_TO));
				break;

			case WID_RP_DETAILS:
				DrawStringMultiLine(r, this->GetDetails());
				break;

			case WID_RP_BAR_SHORT: case WID_RP_BAR_FAST: case WID_RP_BAR_CHEAP: case WID_RP_BAR_REUSE: case WID_RP_BAR_ROOM:
				DrawSliderWidget(r, Colours::Grey, Colours::Grey, TextColour::Black, 0, BAR_MAX, 0, GetBar(widget), nullptr);
				break;
		}
	}

	void OnClick([[maybe_unused]] Point pt, WidgetID widget, int click_count) override
	{
		switch (widget) {
			case WID_RP_SHORTEST: case WID_RP_FASTEST: case WID_RP_CHEAPEST:
				SndClickBeep();
				_route_weights = {0, 0, 0, _route_weights.reuse, _route_weights.room};
				GetBar(widget - WID_RP_SHORTEST + WID_RP_BAR_SHORT) = BAR_MAX;
				this->LineChanged();
				break;

			case WID_RP_TRACKS: {
				DropDownList list;
				for (RouteTracks t : {RouteTracks::Automatic, RouteTracks::One, RouteTracks::Passing, RouteTracks::Two}) {
					list.push_back(MakeDropDownListStringItem(GetString(STR_ROUTE_PLANNER_TRACKS_ONE + to_underlying(t)), to_underlying(t)));
				}
				ShowDropDownList(this, std::move(list), to_underlying(_route_tracks), widget);
				break;
			}

			case WID_RP_OPTIONS:
				SndClickBeep();
				this->show_options = !this->show_options;
				this->CloseChildWindows(WindowClass::DropdownMenu);
				this->GetWidget<NWidgetStacked>(WID_RP_LEFT_SEL)->SetDisplayedPlane(this->show_options ? 1 : 0);
				this->UpdateButtons();
				break;

			case WID_RP_ENDS:
				SndClickBeep();
				ShowStationPicker(this, this->places[0], this->places[1], _route_weights, _route_options, [this]() { this->StationsChanged(); });
				break;

			case WID_RP_OPTIONS_RESET:
				SndClickBeep();
				this->CloseChildWindows(WindowClass::TrainPlanner);
				_route_options = {};
				this->LineChanged();
				break;

			case WID_RP_OPTION_PASSING: case WID_RP_OPTION_SIGNALS: case WID_RP_OPTION_STATIONS: case WID_RP_OPTION_CROSSINGS: case WID_RP_OPTION_DEPOT: {
				DropDownList list;
				for (OptionChoice &choice : this->GetOptionChoices(widget)) list.push_back(MakeDropDownListStringItem(std::move(choice.text), choice.value));
				ShowDropDownList(this, std::move(list), GetOption(_route_options, widget), widget);
				break;
			}

			case WID_RP_TRAINS_LESS: case WID_RP_TRAINS_MORE: {
				SndClickBeep();
				uint8_t trains = this->wanted_trains > 0 ? this->wanted_trains : this->train.trains;
				this->wanted_trains = widget == WID_RP_TRAINS_MORE ? trains + 1 : trains - 1;
				this->LineChanged();
				break;
			}

			case WID_RP_BAR_SHORT: case WID_RP_BAR_FAST: case WID_RP_BAR_CHEAP: case WID_RP_BAR_REUSE: case WID_RP_BAR_ROOM:
				if (this->building || this->failed) break;
				if (ClickSliderWidget(this->GetWidget<NWidgetBase>(widget)->GetCurrentRect(), pt, 0, BAR_MAX, 0, GetBar(widget))) {
					this->LineChanged();
				}
				if (click_count > 0) this->mouse_capture_widget = widget;
				break;

			case WID_RP_CARGO_CHANGE: {
				this->choices = this->plan->trains;
				DropDownList list;
				int selected = -1;
				for (size_t i = 0; i < this->choices.size(); i++) {
					const TrainPlan &p = this->choices[i];
					list.push_back(MakeDropDownListStringItem(GetString(STR_ROUTE_PLANNER_CARGO_CHOICE, CargoSpec::Get(p.cargo)->name, p.yearly), static_cast<int>(i)));
					if (p.cargo == this->train.cargo) selected = static_cast<int>(i);
				}
				ShowDropDownList(this, std::move(list), selected, widget);
				break;
			}

			case WID_RP_ENGINE_CHANGE: {
				this->choices = this->planner.GetTrains().GetAlternatives(this->train, PlanPart::Engine);
				DropDownList list;
				int selected = -1;
				for (size_t i = 0; i < this->choices.size(); i++) {
					const TrainPlan &p = this->choices[i];
					list.push_back(MakeDropDownListStringItem(GetString(STR_TRAIN_PLANNER_CHOICE, GetString(STR_ENGINE_NAME, p.engine), p.yearly), static_cast<int>(i)));
					if (p.engine == this->train.engine) selected = static_cast<int>(i);
				}
				if (!list.empty()) ShowDropDownList(this, std::move(list), selected, widget);
				break;
			}

			case WID_RP_LESS: case WID_RP_MORE: {
				TrainPlan other = this->train;
				if (!this->planner.GetTrains().ChangeWagons(other, other.wagons + (widget == WID_RP_MORE ? 1 : -1))) break;
				SndClickBeep();
				this->train = other;
				this->UpdateButtons();
				break;
			}

			case WID_RP_RESTART:
				SndClickBeep();
				this->Restart();
				break;

			case WID_RP_AROUND: case WID_RP_REMOVE:
				SndClickBeep();
				this->search_again = widget == WID_RP_AROUND;
				RemoveFailedLine();
				this->building = this->removing = true;
				this->steps_left = GetPurchaseStepsLeft();
				this->SetFailed(false);
				break;

			case WID_RP_KEEP:
				SndClickBeep();
				this->Close();
				break;

			case WID_RP_BUILD:
				if (_shift_pressed) {
					/* Only show the price. */
					ShowEstimatedCostOrIncome(this->train.price, _cursor.pos.x, _cursor.pos.y);
					break;
				}
				if (!BuyPlannedTrain(this->train, &this->plan->track)) {
					/* Something is different now, or there is not enough money. */
					this->Search();
					break;
				}
				this->building = true;
				this->steps_left = GetPurchaseStepsLeft();
				this->UpdateButtons();
				break;
		}
	}

	void OnDropdownSelect(WidgetID widget, int index, [[maybe_unused]] int click_result) override
	{
		if (IsInsideMM(widget, WID_RP_OPTION_PASSING, WID_RP_OPTION_DEPOT + 1)) {
			if (this->building || this->failed || index < 0 || GetOption(_route_options, widget) == index) return;
			SetOption(widget, static_cast<uint8_t>(index));
			this->LineChanged();
			return;
		}
		if (widget == WID_RP_TRACKS) {
			if (this->building || this->failed || index < 0 || to_underlying(_route_tracks) == index) return;
			_route_tracks = static_cast<RouteTracks>(index);
			if (_route_tracks != RouteTracks::Two) {
				for (RouteEndStation &end : _route_options.ends) end = {};
				this->CloseChildWindows(WindowClass::TrainPlanner);
			}
			this->wanted_trains = 0;
			this->LineChanged();
			return;
		}
		/* The line may be another one by now. */
		if (this->searching || this->changed || this->building || !IsInsideMM(index, 0, static_cast<int>(this->choices.size()))) return;
		this->train = this->choices[index];
		if (widget == WID_RP_CARGO_CHANGE) this->cargo = this->train.cargo;
		if (widget == WID_RP_ENGINE_CHANGE) this->engine = this->train.engine;
		this->UpdateMap();
		this->UpdateButtons();
	}

	/** @copydoc Window::IsPointPlacement */
	bool IsPointPlacement() const override
	{
		return true;
	}

	/** @copydoc Window::IsMapPicker */
	bool IsMapPicker() const override
	{
		return true;
	}

	void OnPlaceObject([[maybe_unused]] Point pt, TileIndex tile) override
	{
		bool load = this->places[0] == INVALID_TILE;
		TileIndex place = RoutePlanner::FindPlace(tile, load);
		this->problem = STR_NULL;
		if (place == INVALID_TILE) {
			/* Try again. */
			this->problem = STR_ROUTE_PLANNER_NO_PLACE;
			this->SetDirty();
			return;
		}
		SndClickBeep();
		this->places[load ? 0 : 1] = place;
		if (load) {
			this->UpdateMap();
			this->SetDirty();
			return;
		}

		this->planner.Start(this->places[0], this->places[1], _route_weights, {}, this->GetLayout());
		if (StringID reason = this->planner.GetProblem(); reason == STR_ROUTE_PLANNER_SAME_PLACE || reason == STR_ROUTE_PLANNER_NO_CARGO) {
			this->problem = reason;
			this->places[1] = INVALID_TILE;
			this->SetDirty();
			return;
		}
		this->search_begin = std::chrono::steady_clock::now();
		this->searching = true;
		ResetObjectToPlace();
		this->ShowPlan(true);
		this->UpdateMap();
		this->UpdateButtons();
		ScrollMainWindowToTile(TileXY((TileX(this->places[0]) + TileX(place)) / 2, (TileY(this->places[0]) + TileY(place)) / 2));
	}

	void OnPlaceObjectAbort() override
	{
		/* Without places there is nothing to show. */
		if (this->places[1] == INVALID_TILE) this->Close();
	}

	void OnRealtimeTick([[maybe_unused]] uint delta_ms) override
	{
		if (this->sideways != IsSideways()) {
			/* The other layout is needed. */
			RoutePlannerState state = std::move(static_cast<RoutePlannerState &>(*this));
			this->failed = false; // Nothing is decided yet.
			WindowDesc &desc = this->window_desc;
			this->Close();
			new RoutePlannerWindow(desc, std::move(state));
			return;
		}
		if (this->building) {
			if (!IsBuyingTrain()) {
				this->building = this->removing = false;
				if (HasFailedLine()) {
					this->SetFailed(true);
				} else if (this->search_again) {
					this->search_again = false;
					this->Search();
				} else {
					this->Close();
				}
			} else if (size_t left = GetPurchaseStepsLeft(); left != this->steps_left) {
				this->steps_left = left;
				this->SetDirty();
			}
			return;
		}
		/* Without a line there can be a lot to examine; meanwhile the finger may be elsewhere. */
		bool give_up = this->searching && this->changed && std::chrono::steady_clock::now() - this->search_begin > PATIENCE;
		if (this->changed && (!this->searching || give_up)) {
			this->search_begin = std::chrono::steady_clock::now();
			this->planner.Change(_route_weights, this->GetPins(), this->GetLayout());
			this->changed = false;
			this->searching = true;
		}
		if (!this->searching) return;
		if (!this->planner.Step(this->IsWaiting() ? LONG_STEP_TIME : STEP_TIME)) {
			if (this->IsWaiting()) this->SetWidgetDirty(WID_RP_DETAILS);
			return;
		}

		this->searching = false;
		if (!this->planner.GetPlan().has_value() && !this->searched_pins.empty()) {
			/* Go back to what was possible, but only after the finger has stopped looking for a place. */
			if (this->changed || this->moved_pin.has_value()) return;
			if (this->pins == this->good_pins) this->good_pins.clear();
			this->pins = this->good_pins;
			this->PinsChanged();
			this->cannot_bend = true;
			return;
		}
		this->good_pins = this->searched_pins;
		this->problem = this->planner.GetProblem();
		this->plan = this->planner.GetPlan();
		if (this->plan.has_value()) {
			auto it = std::ranges::find(this->plan->trains, this->cargo, &TrainPlan::cargo);
			this->train = it != this->plan->trains.end() ? *it : this->plan->trains.front();
			if (this->engine != EngineID::Invalid() && this->engine != this->train.engine) {
				std::vector<TrainPlan> others = this->planner.GetTrains().GetAlternatives(this->train, PlanPart::Engine);
				if (auto other = std::ranges::find(others, this->engine, &TrainPlan::engine); other != others.end()) this->train = *other;
			}
			if (this->wanted_trains > this->train.trains && !this->changed) {
				this->wanted_trains = this->train.trains;
				this->full = true;
			}
		}
		this->CloseChildWindows(WindowClass::DropdownMenu);
		this->UpdateMap();
		this->UpdateButtons();
	}
};

static constexpr std::initializer_list<NWidgetPart> _nested_route_planner_bars = {
	NWidget(NWID_VERTICAL),
		NWidget(NWID_SELECTION, Colours::Invalid, WID_RP_LEFT_SEL),
		NWidget(NWID_VERTICAL),
		NWidget(NWID_HORIZONTAL, NWidContainerFlag::EqualSize),
			NWidget(WWT_TEXTBTN, Colours::Grey, WID_RP_SHORTEST), SetFill(1, 0), SetStringTip(STR_ROUTE_PLANNER_SHORTEST, STR_ROUTE_PLANNER_SHORTEST_TOOLTIP),
			NWidget(WWT_TEXTBTN, Colours::Grey, WID_RP_FASTEST), SetFill(1, 0), SetStringTip(STR_ROUTE_PLANNER_FASTEST, STR_ROUTE_PLANNER_FASTEST_TOOLTIP),
			NWidget(WWT_TEXTBTN, Colours::Grey, WID_RP_CHEAPEST), SetFill(1, 0), SetStringTip(STR_ROUTE_PLANNER_CHEAPEST, STR_ROUTE_PLANNER_CHEAPEST_TOOLTIP),
		EndContainer(),
		NWidget(WWT_PANEL, Colours::Grey), SetFill(1, 1),
			NWidget(NWID_VERTICAL), SetPadding(WidgetDimensions::unscaled.picker),
				NWidget(NWID_HORIZONTAL), SetPIP(0, WidgetDimensions::unscaled.hsep_wide, 0),
					NWidget(NWID_VERTICAL, NWidContainerFlag::EqualSize),
						NWidget(WWT_TEXT, Colours::Invalid), SetFill(0, 1), SetStringTip(STR_ROUTE_PLANNER_BAR_SHORT),
						NWidget(WWT_TEXT, Colours::Invalid), SetFill(0, 1), SetStringTip(STR_ROUTE_PLANNER_BAR_FAST),
						NWidget(WWT_TEXT, Colours::Invalid), SetFill(0, 1), SetStringTip(STR_ROUTE_PLANNER_BAR_CHEAP),
						NWidget(WWT_TEXT, Colours::Invalid), SetFill(0, 1), SetStringTip(STR_ROUTE_PLANNER_BAR_REUSE),
						NWidget(WWT_TEXT, Colours::Invalid), SetFill(0, 1), SetStringTip(STR_ROUTE_PLANNER_BAR_ROOM),
					EndContainer(),
					NWidget(NWID_VERTICAL, NWidContainerFlag::EqualSize),
						NWidget(WWT_EMPTY, Colours::Invalid, WID_RP_BAR_SHORT), SetFill(1, 0), SetToolTip(STR_ROUTE_PLANNER_BAR_TOOLTIP),
						NWidget(WWT_EMPTY, Colours::Invalid, WID_RP_BAR_FAST), SetFill(1, 0), SetToolTip(STR_ROUTE_PLANNER_BAR_TOOLTIP),
						NWidget(WWT_EMPTY, Colours::Invalid, WID_RP_BAR_CHEAP), SetFill(1, 0), SetToolTip(STR_ROUTE_PLANNER_BAR_TOOLTIP),
						NWidget(WWT_EMPTY, Colours::Invalid, WID_RP_BAR_REUSE), SetFill(1, 0), SetToolTip(STR_ROUTE_PLANNER_BAR_REUSE_TOOLTIP),
						NWidget(WWT_EMPTY, Colours::Invalid, WID_RP_BAR_ROOM), SetFill(1, 0), SetToolTip(STR_ROUTE_PLANNER_BAR_ROOM_TOOLTIP),
					EndContainer(),
				EndContainer(),
				NWidget(NWID_SPACER), SetFill(1, 1),
			EndContainer(),
		EndContainer(),
		EndContainer(),
		NWidget(WWT_PANEL, Colours::Grey), SetFill(1, 1),
			NWidget(NWID_VERTICAL), SetPadding(WidgetDimensions::unscaled.picker),
				NWidget(WWT_DROPDOWN, Colours::Grey, WID_RP_OPTION_PASSING), SetFill(1, 0), SetToolTip(STR_ROUTE_PLANNER_PASSING_TOOLTIP),
				NWidget(WWT_DROPDOWN, Colours::Grey, WID_RP_OPTION_SIGNALS), SetFill(1, 0), SetToolTip(STR_ROUTE_PLANNER_SIGNALS_TOOLTIP),
				NWidget(WWT_PUSHTXTBTN, Colours::Grey, WID_RP_ENDS), SetFill(1, 0), SetToolTip(STR_ROUTE_PLANNER_ENDS_TOOLTIP),
				NWidget(WWT_DROPDOWN, Colours::Grey, WID_RP_OPTION_STATIONS), SetFill(1, 0), SetToolTip(STR_ROUTE_PLANNER_STATIONS_TOOLTIP),
				NWidget(WWT_DROPDOWN, Colours::Grey, WID_RP_OPTION_CROSSINGS), SetFill(1, 0), SetToolTip(STR_ROUTE_PLANNER_CROSSINGS_TOOLTIP),
				NWidget(WWT_DROPDOWN, Colours::Grey, WID_RP_OPTION_DEPOT), SetFill(1, 0), SetToolTip(STR_ROUTE_PLANNER_DEPOT_TOOLTIP),
				NWidget(NWID_SPACER), SetFill(1, 1),
				NWidget(WWT_PUSHTXTBTN, Colours::Grey, WID_RP_OPTIONS_RESET), SetFill(1, 0), SetStringTip(STR_ROUTE_PLANNER_OPTIONS_RESET, STR_ROUTE_PLANNER_OPTIONS_RESET_TOOLTIP),
			EndContainer(),
		EndContainer(),
		EndContainer(),
		NWidget(NWID_HORIZONTAL, NWidContainerFlag::EqualSize),
			NWidget(WWT_DROPDOWN, Colours::Grey, WID_RP_TRACKS), SetFill(1, 0), SetToolTip(STR_ROUTE_PLANNER_TRACKS_TOOLTIP),
		EndContainer(),
		NWidget(WWT_TEXTBTN, Colours::Grey, WID_RP_OPTIONS), SetFill(1, 0), SetToolTip(STR_ROUTE_PLANNER_OPTIONS_TOOLTIP),
	EndContainer(),
};

static constexpr std::initializer_list<NWidgetPart> _nested_route_planner_train = {
	NWidget(NWID_VERTICAL),
		NWidget(WWT_PANEL, Colours::Grey), SetFill(1, 1),
			NWidget(NWID_VERTICAL), SetPIP(0, WidgetDimensions::unscaled.vsep_normal, 0), SetPadding(WidgetDimensions::unscaled.picker),
				NWidget(NWID_HORIZONTAL),
					NWidget(WWT_TEXT, Colours::Invalid, WID_RP_TITLE), SetFill(1, 1),
					NWidget(WWT_PUSHTXTBTN, Colours::Grey, WID_RP_CARGO_CHANGE), SetStringTip(STR_TRAIN_PLANNER_CHANGE, STR_ROUTE_PLANNER_CARGO_TOOLTIP),
				EndContainer(),
				NWidget(NWID_HORIZONTAL),
					NWidget(WWT_TEXT, Colours::Invalid, WID_RP_ENGINE), SetFill(1, 1),
					NWidget(WWT_PUSHTXTBTN, Colours::Grey, WID_RP_ENGINE_CHANGE), SetStringTip(STR_TRAIN_PLANNER_CHANGE, STR_TRAIN_PLANNER_CHANGE_TOOLTIP),
				EndContainer(),
				NWidget(NWID_HORIZONTAL),
					NWidget(WWT_TEXT, Colours::Invalid, WID_RP_WAGONS), SetFill(1, 1),
					NWidget(WWT_PUSHTXTBTN, Colours::Grey, WID_RP_LESS), SetStringTip(STR_TRAIN_PLANNER_LESS, STR_TRAIN_PLANNER_LESS_TOOLTIP),
					NWidget(WWT_PUSHTXTBTN, Colours::Grey, WID_RP_MORE), SetStringTip(STR_TRAIN_PLANNER_MORE, STR_TRAIN_PLANNER_MORE_TOOLTIP),
				EndContainer(),
				NWidget(NWID_HORIZONTAL),
					NWidget(WWT_TEXT, Colours::Invalid, WID_RP_TRAINS), SetFill(1, 1),
					NWidget(WWT_PUSHTXTBTN, Colours::Grey, WID_RP_TRAINS_LESS), SetStringTip(STR_TRAIN_PLANNER_LESS, STR_ROUTE_PLANNER_TRAINS_LESS_TOOLTIP),
					NWidget(WWT_PUSHTXTBTN, Colours::Grey, WID_RP_TRAINS_MORE), SetStringTip(STR_TRAIN_PLANNER_MORE, STR_ROUTE_PLANNER_TRAINS_MORE_TOOLTIP),
				EndContainer(),
				NWidget(WWT_EMPTY, Colours::Invalid, WID_RP_DETAILS), SetFill(1, 0),
				NWidget(WWT_TEXT, Colours::Invalid, WID_RP_TOTAL), SetFill(1, 0),
				NWidget(WWT_TEXT, Colours::Invalid, WID_RP_YEARLY), SetFill(1, 0),
				NWidget(NWID_SPACER), SetFill(1, 1),
			EndContainer(),
		EndContainer(),
		NWidget(NWID_SELECTION, Colours::Invalid, WID_RP_ACTION_SEL),
		NWidget(NWID_HORIZONTAL, NWidContainerFlag::EqualSize),
			NWidget(WWT_PUSHTXTBTN, Colours::Grey, WID_RP_RESTART), SetFill(1, 0), SetStringTip(STR_ROUTE_PLANNER_RESTART, STR_ROUTE_PLANNER_RESTART_TOOLTIP),
			NWidget(WWT_PUSHTXTBTN, Colours::Grey, WID_RP_BUILD), SetFill(1, 0), SetStringTip(STR_ROUTE_PLANNER_BUILD, STR_ROUTE_PLANNER_BUILD_TOOLTIP),
		EndContainer(),
		NWidget(NWID_HORIZONTAL, NWidContainerFlag::EqualSize),
			NWidget(WWT_PUSHTXTBTN, Colours::Grey, WID_RP_AROUND), SetFill(1, 0), SetStringTip(STR_ROUTE_PLANNER_AROUND, STR_ROUTE_PLANNER_AROUND_TOOLTIP),
			NWidget(WWT_PUSHTXTBTN, Colours::Grey, WID_RP_KEEP), SetFill(1, 0), SetStringTip(STR_ROUTE_PLANNER_KEEP, STR_ROUTE_PLANNER_KEEP_TOOLTIP),
			NWidget(WWT_PUSHTXTBTN, Colours::Grey, WID_RP_REMOVE), SetFill(1, 0), SetStringTip(STR_ROUTE_PLANNER_REMOVE, STR_ROUTE_PLANNER_REMOVE_TOOLTIP),
		EndContainer(),
		EndContainer(),
	EndContainer(),
};

/** Make the part with the plan, with the bars above or beside the train. */
static std::unique_ptr<NWidgetBase> MakeRoutePlannerPlan()
{
	std::unique_ptr<NWidgetPIPContainer> both;
	if (IsSideways()) {
		both = std::make_unique<NWidgetHorizontal>();
	} else {
		both = std::make_unique<NWidgetVertical>();
	}
	both->Add(MakeNWidgets(_nested_route_planner_bars, nullptr));
	both->Add(MakeNWidgets(_nested_route_planner_train, nullptr));
	return both;
}

static constexpr std::initializer_list<NWidgetPart> _nested_route_planner_widgets = {
	NWidget(NWID_HORIZONTAL),
		NWidget(WWT_CLOSEBOX, Colours::Grey),
		NWidget(WWT_CAPTION, Colours::Grey, WID_RP_CAPTION), SetStringTip(STR_ROUTE_PLANNER_CAPTION, STR_TOOLTIP_WINDOW_TITLE_DRAG_THIS),
		NWidget(WWT_STICKYBOX, Colours::Grey),
	EndContainer(),
	NWidget(NWID_SELECTION, Colours::Invalid, WID_RP_HELP_SEL),
		NWidget(WWT_PANEL, Colours::Grey), SetFill(1, 1),
			NWidget(WWT_EMPTY, Colours::Invalid, WID_RP_HELP), SetFill(1, 1), SetPadding(WidgetDimensions::unscaled.picker),
		EndContainer(),
	EndContainer(),
	NWidget(NWID_SELECTION, Colours::Invalid, WID_RP_PLAN_SEL),
		NWidgetFunction(MakeRoutePlannerPlan),
	EndContainer(),
};

/** Window definition for planning a line. */
static WindowDesc _route_planner_desc(
	WindowPosition::Automatic, "route_planner", 0, 0,
	WindowClass::TrainPlanner, WindowClass::None,
	{},
	_nested_route_planner_widgets
);

/** Let the player plan a new railway line. */
void ShowRoutePlanner()
{
	CloseWindowByClass(WindowClass::Trouble);
	CloseWindowByClass(WindowClass::TrainPlanner);
	new RoutePlannerWindow(_route_planner_desc);
}

/** Get how far the player is with planning a line, if the window is open. */
std::optional<RoutePlannerStatus> GetRoutePlannerStatus()
{
	const RoutePlannerWindow *w = dynamic_cast<const RoutePlannerWindow *>(FindWindowById(WindowClass::TrainPlanner, ROUTE_PLANNER_NUMBER));
	if (w == nullptr) return std::nullopt;
	return RoutePlannerStatus{w->places[0], w->places[1], w->plan.has_value() ? w->train.price : Money{0}, w->building};
}
