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
static RouteWeights _route_weights{BAR_MAX / 2, BAR_MAX / 2, BAR_MAX / 2}; ///< The last choice of the player.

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
		this->planner.Start(this->places[0], this->places[1], _route_weights, this->GetPins());
		this->searching = true;
		this->changed = false;
		this->UpdateButtons();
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
		for (size_t i = 0; i < pieces.size(); i++) {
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
				for (uint i = 0; i < stop->length; i++) tiles[stop->axis == Axis::X ? TileAddXY(stop->tile, i, 0) : TileAddXY(stop->tile, 0, i)] = true;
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

		bool busy = this->building || this->failed;
		bool ready = this->plan.has_value() && !busy;
		this->SetWidgetsDisabledState(busy, WID_RP_SHORTEST, WID_RP_FASTEST, WID_RP_CHEAPEST, WID_RP_RESTART);
		/* While searching the trains belong to another line already. */
		bool can_change = ready && !this->searching && !this->changed && !this->moved_pin.has_value();
		this->SetWidgetDisabledState(WID_RP_CARGO_CHANGE, !can_change || this->plan->trains.size() < 2);
		this->SetWidgetDisabledState(WID_RP_ENGINE_CHANGE, !can_change);
		this->SetWidgetDisabledState(WID_RP_LESS, !can_change || this->train.wagons <= 1);
		this->SetWidgetDisabledState(WID_RP_MORE, !can_change || this->train.wagons >= this->train.max_wagons);
		this->SetWidgetDisabledState(WID_RP_BUILD, !can_change);
		this->SetDirty();
	}

	/** Get the bar that belongs to a widget. */
	static uint8_t &GetBar(WidgetID widget)
	{
		switch (widget) {
			case WID_RP_BAR_SHORT: return _route_weights.shortest;
			case WID_RP_BAR_FAST: return _route_weights.fastest;
			case WID_RP_BAR_CHEAP: return _route_weights.cheapest;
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

			case WID_RP_BAR_SHORT: case WID_RP_BAR_FAST: case WID_RP_BAR_CHEAP:
				size.width = std::max<uint>(size.width, ScaleGUITrad(this->sideways ? 100 : 150));
				size.height = std::max(size.height, TouchDp(32));
				break;

			case WID_RP_TITLE: case WID_RP_ENGINE: case WID_RP_WAGONS:
				/* Names can be long; do not let them decide about the size of the window. */
				size.width = ScaleGUITrad(150);
				size.height = GetCharacterHeight(FontSize::Normal) + padding.height;
				break;

			case WID_RP_DETAILS:
				size.width = ScaleGUITrad(250);
				size.height = 3 * GetCharacterHeight(FontSize::Normal) + padding.height;
				break;

			case WID_RP_LESS: case WID_RP_MORE:
				size = maxdim(size, {TouchDp(44), TouchDp(36)});
				break;

			case WID_RP_SHORTEST: case WID_RP_FASTEST: case WID_RP_CHEAPEST: case WID_RP_CARGO_CHANGE: case WID_RP_ENGINE_CHANGE:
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
			case WID_RP_TITLE: case WID_RP_ENGINE: case WID_RP_WAGONS: case WID_RP_TOTAL: case WID_RP_YEARLY:
				if (!this->plan.has_value()) return {};
				break;
			default: return this->Window::GetWidgetString(widget, stringid);
		}
		switch (widget) {
			case WID_RP_TITLE: return GetString(p.both_ways ? STR_TRAIN_PLANNER_ITEM_BOTH_WAYS : STR_TRAIN_PLANNER_ITEM_ONE_WAY, CargoSpec::Get(p.cargo)->name, GetPlannedStopName(p.from), GetPlannedStopName(p.to));
			case WID_RP_ENGINE: return GetString(STR_TRAIN_PLANNER_ENGINE, p.engine);
			case WID_RP_WAGONS: return GetString(STR_TRAIN_PLANNER_WAGONS, p.wagons, p.wagon);
			case WID_RP_TOTAL: return GetString(p.price > GetAvailableMoney(_local_company) ? STR_ROUTE_PLANNER_TOTAL_TOO_EXPENSIVE : STR_TRAIN_PLANNER_TOTAL, p.price);
			case WID_RP_YEARLY: return p.yearly < 0 ? GetString(STR_ROUTE_PLANNER_LOSS, -p.yearly) : GetString(STR_TRAIN_PLANNER_YEARLY, p.yearly);
			default: NOT_REACHED();
		}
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
		return GetString(STR_ROUTE_PLANNER_LINE, this->plan->length / 100, extra, std::max<uint>(1, this->train.ticks / Ticks::DAY_TICKS)) + "\n" +
			GetString(this->cannot_bend ? STR_ROUTE_PLANNER_CANNOT_BEND : this->pins.empty() ? STR_ROUTE_PLANNER_BEND : STR_ROUTE_PLANNER_BENT);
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

			case WID_RP_BAR_SHORT: case WID_RP_BAR_FAST: case WID_RP_BAR_CHEAP:
				DrawSliderWidget(r, Colours::Grey, Colours::Grey, TextColour::Black, 0, BAR_MAX, 0, GetBar(widget), nullptr);
				break;
		}
	}

	void OnClick([[maybe_unused]] Point pt, WidgetID widget, int click_count) override
	{
		switch (widget) {
			case WID_RP_SHORTEST: case WID_RP_FASTEST: case WID_RP_CHEAPEST:
				SndClickBeep();
				_route_weights = {0, 0, 0};
				GetBar(widget - WID_RP_SHORTEST + WID_RP_BAR_SHORT) = BAR_MAX;
				this->cannot_bend = false;
				this->changed = true;
				this->UpdateButtons();
				break;

			case WID_RP_BAR_SHORT: case WID_RP_BAR_FAST: case WID_RP_BAR_CHEAP:
				if (this->building || this->failed) break;
				if (ClickSliderWidget(this->GetWidget<NWidgetBase>(widget)->GetCurrentRect(), pt, 0, BAR_MAX, 0, GetBar(widget))) {
					this->changed = true;
					this->UpdateButtons();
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
		/* The line may be another one by now. */
		if (this->searching || this->changed || this->building || !IsInsideMM(index, 0, static_cast<int>(this->choices.size()))) return;
		this->train = this->choices[index];
		if (widget == WID_RP_CARGO_CHANGE) this->cargo = this->train.cargo;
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

		this->planner.Start(this->places[0], this->places[1], _route_weights);
		if (StringID reason = this->planner.GetProblem(); reason == STR_ROUTE_PLANNER_SAME_PLACE || reason == STR_ROUTE_PLANNER_NO_CARGO) {
			this->problem = reason;
			this->places[1] = INVALID_TILE;
			this->SetDirty();
			return;
		}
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
			this->planner.Change(_route_weights, this->GetPins());
			this->changed = false;
			this->searching = true;
		}
		if (!this->searching || !this->planner.Step(STEP_TIME)) return;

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
		}
		this->CloseChildWindows(WindowClass::DropdownMenu);
		this->UpdateMap();
		this->UpdateButtons();
	}
};

static constexpr std::initializer_list<NWidgetPart> _nested_route_planner_bars = {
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
					EndContainer(),
					NWidget(NWID_VERTICAL, NWidContainerFlag::EqualSize),
						NWidget(WWT_EMPTY, Colours::Invalid, WID_RP_BAR_SHORT), SetFill(1, 0), SetToolTip(STR_ROUTE_PLANNER_BAR_TOOLTIP),
						NWidget(WWT_EMPTY, Colours::Invalid, WID_RP_BAR_FAST), SetFill(1, 0), SetToolTip(STR_ROUTE_PLANNER_BAR_TOOLTIP),
						NWidget(WWT_EMPTY, Colours::Invalid, WID_RP_BAR_CHEAP), SetFill(1, 0), SetToolTip(STR_ROUTE_PLANNER_BAR_TOOLTIP),
					EndContainer(),
				EndContainer(),
				NWidget(NWID_SPACER), SetFill(1, 1),
			EndContainer(),
		EndContainer(),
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
				NWidget(WWT_EMPTY, Colours::Invalid, WID_RP_DETAILS), SetFill(1, 0),
				NWidget(WWT_TEXT, Colours::Invalid, WID_RP_TOTAL), SetFill(1, 0),
				NWidget(WWT_TEXT, Colours::Invalid, WID_RP_YEARLY), SetFill(1, 0),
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
