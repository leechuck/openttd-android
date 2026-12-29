/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

/** @file train_planner_gui.cpp Window with suggestions for new trains. */

#include "stdafx.h"
#include "train_planner_gui.h"
#include "cargotype.h"
#include "company_base.h"
#include "company_func.h"
#include "core/geometry_func.hpp"
#include "dropdown_func.h"
#include "dropdown_type.h"
#include "gfx_func.h"
#include "gui.h"
#include "map_func.h"
#include "sound_func.h"
#include "strings_func.h"
#include "tilehighlight_func.h"
#include "timer/timer_game_tick.h"
#include "touch_func.h"
#include "train_planner_build.h"
#include "viewport_func.h"
#include "window_func.h"
#include "window_gui.h"
#include "zoom_func.h"

#include "widgets/train_planner_widget.h"

#include "table/sprites.h"
#include "table/strings.h"

#include "safeguards.h"

static PlanStyle _plan_style = PlanStyle::Profit; ///< The last choice of the player.

/** Window with suggestions for new trains. */
struct TrainPlannerWindow : Window {
	static constexpr int PLANE_LIST = 0; ///< The suggestions.
	static constexpr int PLANE_DETAILS = 1; ///< A single one.
	static constexpr std::chrono::milliseconds STEP_TIME{6}; ///< How long to search per frame; the game has to go on.

	TrainPlanner planner; ///< Looks for trains.
	Scrollbar *vscroll; ///< Scrollbar of the suggestions.
	TileIndex track; ///< The chosen track, or \c INVALID_TILE.
	std::optional<TrainPlan> plan; ///< The suggestion that is shown.
	std::vector<TrainPlan> choices; ///< What is in the open menu.
	bool searching = true; ///< Whether it is still looking.
	bool buying = false; ///< Whether a train is being bought.
	uint line_height = 0; ///< Height of a line in the list.

	TrainPlannerWindow(WindowDesc &desc, TileIndex track) : Window(desc), track(track)
	{
		this->CreateNestedTree();
		this->vscroll = this->GetScrollbar(WID_TP_SCROLLBAR);
		this->GetWidget<NWidgetStacked>(WID_TP_PLANE)->SetDisplayedPlane(PLANE_LIST);
		this->FinishInitNested(0);
		this->Search();
	}

	void Close([[maybe_unused]] int data = 0) override
	{
		SetViewportPlannedTiles({});
		this->Window::Close();
	}

	/** Look for trains from the beginning. */
	void Search()
	{
		this->planner.Start(_plan_style, this->track);
		this->searching = true;
		this->ShowDetails({});
	}

	/** Show the details of a suggestion, or the list. */
	void ShowDetails(const std::optional<TrainPlan> &plan)
	{
		bool other_plane = plan.has_value() != this->plan.has_value();
		this->plan = plan;
		this->CloseChildWindows(WindowClass::DropdownMenu);
		if (other_plane) {
			this->GetWidget<NWidgetStacked>(WID_TP_PLANE)->SetDisplayedPlane(plan.has_value() ? PLANE_DETAILS : PLANE_LIST);
			this->ReInit();
		}
		this->UpdateMap();
		this->UpdateButtons();
	}

	/** Show the suggestion on the map. */
	void UpdateMap()
	{
		std::map<TileIndex, bool> tiles;
		if (this->plan.has_value()) {
			for (TileIndex tile : this->planner.GetWay(*this->plan)) tiles[tile] = false;
			for (const PlannedStop *stop : {&this->plan->from, &this->plan->to}) {
				if (stop->kind == PlannedStop::Kind::Existing) continue;
				for (uint i = 0; i < stop->length; i++) tiles[stop->axis == Axis::X ? TileAddXY(stop->tile, i, 0) : TileAddXY(stop->tile, 0, i)] = true;
			}
			if (this->plan->depot.IsNew()) tiles[this->plan->depot.tile] = true;
		}
		SetViewportPlannedTiles(std::move(tiles));
	}

	/** Scroll to the middle of the way of the suggestion. */
	void ScrollToPlan()
	{
		TileIndex a = this->plan->from.tile, b = this->plan->to.tile;
		ScrollMainWindowToTile(TileXY((TileX(a) + TileX(b)) / 2, (TileY(a) + TileY(b)) / 2));
	}

	/** Make the buttons show what is possible. */
	void UpdateButtons()
	{
		this->SetWidgetLoweredState(WID_TP_PROFIT, _plan_style == PlanStyle::Profit);
		this->SetWidgetLoweredState(WID_TP_CHEAPEST, _plan_style == PlanStyle::Cheapest);
		this->SetWidgetLoweredState(WID_TP_FASTEST, _plan_style == PlanStyle::Fastest);
		this->SetWidgetDisabledState(WID_TP_PICK, !Company::IsValidID(_local_company));
		if (this->plan.has_value()) {
			this->SetWidgetDisabledState(WID_TP_LESS, this->plan->wagons <= 1);
			this->SetWidgetDisabledState(WID_TP_MORE, this->plan->wagons >= this->plan->max_wagons);
			this->SetWidgetDisabledState(WID_TP_BUY, this->buying);
		}
		this->vscroll->SetCount(this->planner.GetPlans().size());
		this->SetDirty();
	}

	void UpdateWidgetSize(WidgetID widget, Dimension &size, const Dimension &padding, [[maybe_unused]] Dimension &fill, Dimension &resize) override
	{
		switch (widget) {
			case WID_TP_LIST:
				this->line_height = GetCharacterHeight(FontSize::Normal);
				resize.height = std::max<uint>(3 * this->line_height + WidgetDimensions::scaled.framerect.Vertical() + WidgetDimensions::scaled.vsep_wide, TouchDp(56));
				size.width = std::max<uint>(size.width, ScaleGUITrad(270));
				size.height = 3 * resize.height;
				fill.height = resize.height;
				break;

			case WID_TP_TITLE: case WID_TP_ENGINE: case WID_TP_WAGONS: case WID_TP_FROM: case WID_TP_TO:
				/* Names can be long; do not let them decide about the size of the window. */
				size.width = ScaleGUITrad(150);
				size.height = GetCharacterHeight(FontSize::Normal) + padding.height;
				break;

			case WID_TP_DETAILS:
				size.width = ScaleGUITrad(250);
				size.height = 2 * GetCharacterHeight(FontSize::Normal) + padding.height;
				break;

			case WID_TP_LESS: case WID_TP_MORE:
				size = maxdim(size, {TouchDp(44), TouchDp(36)});
				break;

			case WID_TP_ENGINE_CHANGE: case WID_TP_FROM_CHANGE: case WID_TP_TO_CHANGE: case WID_TP_PROFIT: case WID_TP_CHEAPEST: case WID_TP_FASTEST: case WID_TP_PICK:
				size.height = std::max(size.height, TouchDp(36));
				break;

			case WID_TP_BACK: case WID_TP_BUY:
				size.height = std::max(size.height, TouchDp(44));
				break;
		}
	}

	/** Get the text for a stop in the details. */
	static std::string GetStopText(const PlannedStop &stop)
	{
		std::string name = GetPlannedStopName(stop);
		if (stop.kind == PlannedStop::Kind::Existing) return name;
		return GetString(stop.kind == PlannedStop::Kind::OnLine ? STR_TRAIN_PLANNER_ON_LINE : STR_TRAIN_PLANNER_NEW_STOP, name);
	}

	/** Get what is carried from where to where. */
	static std::string GetTitle(const TrainPlan &p)
	{
		return GetString(p.both_ways ? STR_TRAIN_PLANNER_ITEM_BOTH_WAYS : STR_TRAIN_PLANNER_ITEM_ONE_WAY, CargoSpec::Get(p.cargo)->name, GetPlannedStopName(p.from), GetPlannedStopName(p.to));
	}

	/** Get what has to be built. */
	static std::string GetBuildText(const TrainPlan &p)
	{
		uint stations = (p.from.kind != PlannedStop::Kind::Existing ? 1 : 0) + (p.to.kind != PlannedStop::Kind::Existing ? 1 : 0);
		static constexpr StringID texts[2][3] = {
			{STR_EMPTY, STR_TRAIN_PLANNER_ITEM_BUILDS_STATION, STR_TRAIN_PLANNER_ITEM_BUILDS_STATIONS},
			{STR_TRAIN_PLANNER_ITEM_BUILDS_DEPOT, STR_TRAIN_PLANNER_ITEM_BUILDS_STATION_DEPOT, STR_TRAIN_PLANNER_ITEM_BUILDS_STATIONS_DEPOT},
		};
		return GetString(texts[p.depot.IsNew() ? 1 : 0][stations]);
	}

	std::string GetWidgetString(WidgetID widget, StringID stringid) const override
	{
		if (widget == WID_TP_PICK) return GetString(this->track == INVALID_TILE ? STR_TRAIN_PLANNER_PICK : STR_TRAIN_PLANNER_ALL);
		if (!this->plan.has_value()) return this->Window::GetWidgetString(widget, stringid);

		const TrainPlan &p = *this->plan;
		switch (widget) {
			case WID_TP_TITLE: return GetTitle(p);
			case WID_TP_ENGINE: return GetString(STR_TRAIN_PLANNER_ENGINE, p.engine);
			case WID_TP_WAGONS: return GetString(STR_TRAIN_PLANNER_WAGONS, p.wagons, p.wagon);
			case WID_TP_FROM: return GetString(STR_TRAIN_PLANNER_FROM, GetStopText(p.from));
			case WID_TP_TO: return GetString(STR_TRAIN_PLANNER_TO, GetStopText(p.to));
			case WID_TP_TOTAL: return GetString(STR_TRAIN_PLANNER_TOTAL, p.price);
			case WID_TP_YEARLY: return GetString(STR_TRAIN_PLANNER_YEARLY, p.profit);
			default: return this->Window::GetWidgetString(widget, stringid);
		}
	}

	void DrawWidget(const Rect &r, WidgetID widget) const override
	{
		if (widget == WID_TP_DETAILS && this->plan.has_value()) {
			const TrainPlan &p = *this->plan;
			bool blocks = p.from.kind == PlannedStop::Kind::OnLine || p.to.kind == PlannedStop::Kind::OnLine;
			std::string text = this->buying ? GetString(STR_TRAIN_PLANNER_BUYING) : blocks ? GetString(STR_TRAIN_PLANNER_ON_LINE_WARNING) :
				GetString(STR_TRAIN_PLANNER_DETAILS, std::max<uint>(1, p.ticks / Ticks::DAY_TICKS), GetBuildText(p));
			DrawStringMultiLine(r, text);
			return;
		}
		if (widget != WID_TP_LIST) return;

		std::span<const TrainPlan> plans = this->planner.GetPlans();
		if (plans.empty()) {
			StringID text = this->searching ? STR_TRAIN_PLANNER_SEARCHING : this->planner.GetProblem();
			if (text != STR_NULL) DrawStringMultiLine(r.Shrink(WidgetDimensions::scaled.framerect), text);
			return;
		}

		/* Not the step of the window: that also depends on the details. */
		const int row_height = this->GetWidget<NWidgetBase>(WID_TP_LIST)->resize_y;
		Rect row = r.WithHeight(row_height);
		Money money = GetAvailableMoney(_local_company);
		auto [first, last] = this->vscroll->GetVisibleRangeIterators(plans);
		for (auto it = first; it != last; ++it) {
			const TrainPlan &p = *it;
			Rect ir = row.Shrink(WidgetDimensions::scaled.framerect);
			ir.top = CentreBounds(ir.top, ir.bottom, 3 * this->line_height);
			DrawString(ir, GetTitle(p));
			ir.top += this->line_height;
			DrawString(ir, GetString(STR_TRAIN_PLANNER_ITEM_AMOUNT, p.cargo, p.amount, p.distance, GetBuildText(p)));
			ir.top += this->line_height;
			if (p.price > money) {
				DrawString(ir, GetString(STR_TRAIN_PLANNER_ITEM_TOO_EXPENSIVE, p.wagons, p.price));
			} else {
				DrawString(ir, GetString(STR_TRAIN_PLANNER_ITEM_PRICE, p.wagons, p.price, p.profit));
			}
			if (it + 1 != last) GfxFillRect(row.left + WidgetDimensions::scaled.framerect.left, row.bottom, row.right - WidgetDimensions::scaled.framerect.right, row.bottom, PC_GREY);
			row = row.Translate(0, row_height);
		}
	}

	/** Let the player choose between other possibilities. */
	void ShowChoices(PlanPart part, WidgetID widget)
	{
		this->choices = this->planner.GetAlternatives(*this->plan, part);
		DropDownList list;
		int selected = -1;
		for (size_t i = 0; i < this->choices.size(); i++) {
			const TrainPlan &p = this->choices[i];
			std::string name = part == PlanPart::Engine ? GetString(STR_ENGINE_NAME, p.engine) : GetStopText(part == PlanPart::From ? p.from : p.to);
			list.push_back(MakeDropDownListStringItem(GetString(STR_TRAIN_PLANNER_CHOICE, name, p.profit), static_cast<int>(i)));
			if (part == PlanPart::Engine ? p.engine == this->plan->engine : p.route == this->plan->route) selected = static_cast<int>(i);
		}
		if (!list.empty()) ShowDropDownList(this, std::move(list), selected, widget);
	}

	void OnDropdownSelect([[maybe_unused]] WidgetID widget, int index, [[maybe_unused]] int click_result) override
	{
		if (!this->plan.has_value() || !IsInsideMM(index, 0, static_cast<int>(this->choices.size()))) return;
		TrainPlan chosen = this->choices[index];
		this->ShowDetails(chosen);
		if (widget != WID_TP_ENGINE_CHANGE) this->ScrollToPlan();
	}

	void OnClick([[maybe_unused]] Point pt, WidgetID widget, [[maybe_unused]] int click_count) override
	{
		switch (widget) {
			case WID_TP_PROFIT: case WID_TP_CHEAPEST: case WID_TP_FASTEST:
				_plan_style = static_cast<PlanStyle>(widget - WID_TP_PROFIT);
				SndClickBeep();
				this->planner.SetStyle(_plan_style);
				this->vscroll->SetPosition(0);
				this->UpdateButtons();
				break;

			case WID_TP_LIST: {
				auto plans = this->planner.GetPlans();
				auto it = this->vscroll->GetScrolledItemFromWidget(plans, pt.y, this, WID_TP_LIST);
				if (it == plans.end()) break;
				SndClickBeep();
				TrainPlan chosen = *it;
				this->ShowDetails(chosen);
				this->ScrollToPlan();
				break;
			}

			case WID_TP_PICK:
				SndClickBeep();
				if (this->track != INVALID_TILE) {
					this->track = INVALID_TILE;
					this->Search();
				} else if (this->IsWidgetLowered(WID_TP_PICK)) {
					ResetObjectToPlace();
				} else {
					SetObjectToPlaceWnd(SPR_CURSOR_MOUSE, PAL_NONE, HT_RECT, this);
					this->LowerWidget(WID_TP_PICK);
					this->SetDirty();
				}
				break;

			case WID_TP_ENGINE_CHANGE: this->ShowChoices(PlanPart::Engine, widget); break;
			case WID_TP_FROM_CHANGE: this->ShowChoices(PlanPart::From, widget); break;
			case WID_TP_TO_CHANGE: this->ShowChoices(PlanPart::To, widget); break;

			case WID_TP_LESS: case WID_TP_MORE: {
				TrainPlan changed = *this->plan;
				if (!this->planner.ChangeWagons(changed, changed.wagons + (widget == WID_TP_MORE ? 1 : -1))) break;
				SndClickBeep();
				this->plan = changed;
				this->UpdateButtons();
				break;
			}

			case WID_TP_BACK:
				SndClickBeep();
				this->ShowDetails({});
				break;

			case WID_TP_BUY:
				if (_shift_pressed) {
					/* Only show the price. */
					ShowEstimatedCostOrIncome(this->plan->price, _cursor.pos.x, _cursor.pos.y);
					break;
				}
				if (!BuyPlannedTrain(*this->plan)) {
					/* Something is different now, or there is not enough money. */
					this->Search();
					break;
				}
				this->buying = true;
				this->UpdateButtons();
				break;
		}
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
		ResetObjectToPlace();
		this->track = tile;
		this->Search();
	}

	void OnPlaceObjectAbort() override
	{
		this->RaiseWidget(WID_TP_PICK);
		this->SetDirty();
	}

	void OnResize() override
	{
		this->vscroll->SetCapacityFromWidget(this, WID_TP_LIST);
	}

	void OnRealtimeTick([[maybe_unused]] uint delta_ms) override
	{
		if (this->buying && !IsBuyingTrain()) {
			this->buying = false;
			this->Close();
			return;
		}
		if (!this->searching || !this->planner.Step(STEP_TIME)) return;
		this->searching = false;
		this->vscroll->SetPosition(0);
		this->UpdateButtons();
	}
};

static constexpr std::initializer_list<NWidgetPart> _nested_train_planner_widgets = {
	NWidget(NWID_HORIZONTAL),
		NWidget(WWT_CLOSEBOX, Colours::Grey),
		NWidget(WWT_CAPTION, Colours::Grey, WID_TP_CAPTION), SetStringTip(STR_TRAIN_PLANNER_CAPTION, STR_TOOLTIP_WINDOW_TITLE_DRAG_THIS),
		NWidget(WWT_STICKYBOX, Colours::Grey),
	EndContainer(),
	NWidget(NWID_SELECTION, Colours::Invalid, WID_TP_PLANE),
		NWidget(NWID_VERTICAL),
			NWidget(NWID_HORIZONTAL, NWidContainerFlag::EqualSize),
				NWidget(WWT_TEXTBTN, Colours::Grey, WID_TP_PROFIT), SetFill(1, 0), SetResize(1, 0), SetStringTip(STR_TRAIN_PLANNER_PROFIT, STR_TRAIN_PLANNER_PROFIT_TOOLTIP),
				NWidget(WWT_TEXTBTN, Colours::Grey, WID_TP_CHEAPEST), SetFill(1, 0), SetResize(1, 0), SetStringTip(STR_TRAIN_PLANNER_CHEAPEST, STR_TRAIN_PLANNER_CHEAPEST_TOOLTIP),
				NWidget(WWT_TEXTBTN, Colours::Grey, WID_TP_FASTEST), SetFill(1, 0), SetResize(1, 0), SetStringTip(STR_TRAIN_PLANNER_FASTEST, STR_TRAIN_PLANNER_FASTEST_TOOLTIP),
			EndContainer(),
			NWidget(NWID_HORIZONTAL),
				NWidget(WWT_PANEL, Colours::Grey, WID_TP_LIST), SetScrollbar(WID_TP_SCROLLBAR), SetToolTip(STR_TRAIN_PLANNER_LIST_TOOLTIP), SetFill(1, 1), SetResize(1, 1), EndContainer(),
				NWidget(NWID_VSCROLLBAR, Colours::Grey, WID_TP_SCROLLBAR),
			EndContainer(),
			NWidget(NWID_HORIZONTAL),
				NWidget(WWT_TEXTBTN, Colours::Grey, WID_TP_PICK), SetFill(1, 1), SetResize(1, 0), SetToolTip(STR_TRAIN_PLANNER_PICK_TOOLTIP),
				NWidget(WWT_RESIZEBOX, Colours::Grey),
			EndContainer(),
		EndContainer(),
		NWidget(NWID_VERTICAL),
			NWidget(WWT_PANEL, Colours::Grey), SetFill(1, 1), SetResize(1, 1),
				NWidget(NWID_VERTICAL), SetPIP(0, WidgetDimensions::unscaled.vsep_normal, 0), SetPadding(WidgetDimensions::unscaled.picker),
					NWidget(WWT_TEXT, Colours::Invalid, WID_TP_TITLE), SetFill(1, 0), SetResize(1, 0),
					NWidget(NWID_HORIZONTAL),
						NWidget(WWT_TEXT, Colours::Invalid, WID_TP_ENGINE), SetFill(1, 1), SetResize(1, 0),
						NWidget(WWT_PUSHTXTBTN, Colours::Grey, WID_TP_ENGINE_CHANGE), SetStringTip(STR_TRAIN_PLANNER_CHANGE, STR_TRAIN_PLANNER_CHANGE_TOOLTIP),
					EndContainer(),
					NWidget(NWID_HORIZONTAL),
						NWidget(WWT_TEXT, Colours::Invalid, WID_TP_WAGONS), SetFill(1, 1), SetResize(1, 0),
						NWidget(WWT_PUSHTXTBTN, Colours::Grey, WID_TP_LESS), SetStringTip(STR_TRAIN_PLANNER_LESS, STR_TRAIN_PLANNER_LESS_TOOLTIP),
						NWidget(WWT_PUSHTXTBTN, Colours::Grey, WID_TP_MORE), SetStringTip(STR_TRAIN_PLANNER_MORE, STR_TRAIN_PLANNER_MORE_TOOLTIP),
					EndContainer(),
					NWidget(NWID_HORIZONTAL),
						NWidget(WWT_TEXT, Colours::Invalid, WID_TP_FROM), SetFill(1, 1), SetResize(1, 0),
						NWidget(WWT_PUSHTXTBTN, Colours::Grey, WID_TP_FROM_CHANGE), SetStringTip(STR_TRAIN_PLANNER_CHANGE, STR_TRAIN_PLANNER_CHANGE_TOOLTIP),
					EndContainer(),
					NWidget(NWID_HORIZONTAL),
						NWidget(WWT_TEXT, Colours::Invalid, WID_TP_TO), SetFill(1, 1), SetResize(1, 0),
						NWidget(WWT_PUSHTXTBTN, Colours::Grey, WID_TP_TO_CHANGE), SetStringTip(STR_TRAIN_PLANNER_CHANGE, STR_TRAIN_PLANNER_CHANGE_TOOLTIP),
					EndContainer(),
					NWidget(WWT_EMPTY, Colours::Invalid, WID_TP_DETAILS), SetFill(1, 0), SetResize(1, 0),
					NWidget(WWT_TEXT, Colours::Invalid, WID_TP_TOTAL), SetFill(1, 0), SetResize(1, 0),
					NWidget(WWT_TEXT, Colours::Invalid, WID_TP_YEARLY), SetFill(1, 0), SetResize(1, 0),
				EndContainer(),
			EndContainer(),
			NWidget(NWID_HORIZONTAL, NWidContainerFlag::EqualSize),
				NWidget(WWT_PUSHTXTBTN, Colours::Grey, WID_TP_BACK), SetFill(1, 0), SetResize(1, 0), SetStringTip(STR_TRAIN_PLANNER_BACK, STR_TRAIN_PLANNER_BACK_TOOLTIP),
				NWidget(WWT_PUSHTXTBTN, Colours::Grey, WID_TP_BUY), SetFill(1, 0), SetResize(1, 0), SetStringTip(STR_TRAIN_PLANNER_BUY, STR_TRAIN_PLANNER_BUY_TOOLTIP),
			EndContainer(),
		EndContainer(),
	EndContainer(),
};

/** Window definition for the suggestions. */
static WindowDesc _train_planner_desc(
	WindowPosition::Automatic, "train_planner", 300, 220,
	WindowClass::TrainPlanner, WindowClass::None,
	{},
	_nested_train_planner_widgets
);

/**
 * Show suggestions for new trains.
 * @param track Only show what is possible on the track connected to this, or \c INVALID_TILE for everything.
 */
void ShowTrainPlanner(TileIndex track)
{
	CloseWindowByClass(WindowClass::Trouble);
	CloseWindowByClass(WindowClass::TrainPlanner);
	new TrainPlannerWindow(_train_planner_desc, track);
}
