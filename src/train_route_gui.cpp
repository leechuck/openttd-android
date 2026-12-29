/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

/** @file train_route_gui.cpp Shows the stops of a train one by one. */

#include "stdafx.h"

#include "train_route_gui.h"

#include "cargotype.h"
#include "company_func.h"
#include "gfx_func.h"
#include "gui.h"
#include "order_base.h"
#include "station_base.h"
#include "strings_func.h"
#include "timer/timer.h"
#include "timer/timer_window.h"
#include "touch_func.h"
#include "train.h"
#include "train_route.h"
#include "viewport_func.h"
#include "window_func.h"
#include "window_gui.h"
#include "zoom_func.h"

#include "widgets/trouble_widget.h"

#include "table/strings.h"

#include "safeguards.h"

static constexpr int ROUTE_NUMBER = 1; ///< Window number; the other one of its class tells what is wrong.

/** Window that shows the stops of a train one by one. */
struct RouteWindow : Window {
	VehicleID train; ///< The train.
	size_t current = 0; ///< The stop that is shown.
	std::vector<RouteStop> stops; ///< All stops.
	std::string text; ///< The description of the stop.
	bool no_depot = false; ///< Whether the player asked for service, but there is no depot.

	RouteWindow(WindowDesc &desc, const Train *v) : Window(desc), train(v->index)
	{
		this->stops = GetRouteStops(v);
		/* Begin where the train is going. */
		for (size_t i = 0; i < this->stops.size(); i++) {
			if (this->stops[i].order == v->cur_real_order_index) this->current = i;
		}
		this->text = this->GetText(v);
		this->InitNested(ROUTE_NUMBER);
		this->UpdateButtons(v);
		this->UpdateMap(v);
		this->GoTo();
	}

	void Close([[maybe_unused]] int data = 0) override
	{
		SetViewportPlannedTiles({});
		this->Window::Close();
	}

	/** Get the train, or \c nullptr when it does not exist any more. */
	const Train *GetTrain() const
	{
		const Train *v = Train::GetIfValid(this->train);
		return v != nullptr && v->IsFrontEngine() ? v : nullptr;
	}

	/** Get the name of a stop. */
	static std::string GetStopName(const RouteStop &stop)
	{
		if (stop.depot) return GetString(stop.tile != INVALID_TILE ? STR_ROUTE_DEPOT : STR_ROUTE_NEAREST_DEPOT);
		const BaseStation *st = BaseStation::GetIfValid(stop.station);
		return st != nullptr ? std::string{st->GetCachedName()} : std::string{};
	}

	/** Tell what a train does at a station. */
	static StringID GetAction(const Order &order)
	{
		if (order.IsType(OT_GOTO_WAYPOINT) || order.GetNonStopType().Test(OrderNonStopFlag::GoVia)) return STR_ROUTE_PASSES;
		if (order.IsFullLoadOrder()) return STR_ROUTE_FULL_LOAD;
		if (order.GetLoadType() == OrderLoadType::NoLoad) return STR_ROUTE_ONLY_UNLOADS;
		return STR_ROUTE_LOADS;
	}

	/** Describe the stop. */
	std::string GetText(const Train *v) const
	{
		if (this->stops.empty()) return GetString(STR_ROUTE_EMPTY);
		const RouteStop &stop = this->stops[this->current];
		const Order &order = *v->GetOrder(stop.order);
		std::string text = GetString(STR_ROUTE_STOP, this->current + 1, this->stops.size(), GetStopName(stop));
		if (stop.order == v->cur_real_order_index) text += " " + GetString(v->current_order.IsType(OT_LOADING) && v->last_station_visited == stop.station ? STR_ROUTE_IS_HERE : STR_ROUTE_ON_THE_WAY);
		text += "\n";
		if (stop.depot) {
			text += GetString(order.GetDepotActionType().Test(OrderDepotActionFlag::Halt) ? STR_ROUTE_DEPOT_STOPS : order.GetDepotOrderType().Test(OrderDepotTypeFlag::Service) ? STR_ROUTE_DEPOT_IF_NEEDED : STR_ROUTE_DEPOT_ALWAYS);
		} else {
			StringID action = GetAction(order);
			text += GetString(action);
			const Station *st = Station::GetIfValid(stop.station);
			std::set<CargoType> cargoes;
			for (const Vehicle *u = v; u != nullptr && action != STR_ROUTE_PASSES && st != nullptr; u = u->Next()) {
				if (u->cargo_cap == 0 || !cargoes.insert(u->cargo_type).second || cargoes.size() > 2) continue;
				const GoodsEntry &ge = st->goods[u->cargo_type];
				if (ge.HasRating()) text += " " + GetString(STR_ROUTE_CARGO, u->cargo_type, ge.AvailableCount(), ge.rating * 100 / MAX_STATION_RATING);
			}
		}
		text += "\n";
		if (this->stops.size() > 1) {
			const RouteStop &next = this->stops[(this->current + 1) % this->stops.size()];
			if (stop.tile != INVALID_TILE && next.tile != INVALID_TILE) text += GetString(STR_ROUTE_NEXT, GetStopName(next), DistanceManhattan(stop.tile, next.tile)) + " ";
		}
		text += GetString(STR_ROUTE_SHARED, v->orders->GetNumVehicles());
		if (this->no_depot) text += "\n" + GetString(STR_ROUTE_NO_DEPOT);
		return text;
	}

	/** Make the buttons show what is possible. */
	void UpdateButtons(const Train *v)
	{
		bool empty = this->stops.empty(), own = v->owner == _local_company;
		this->SetWidgetsDisabledState(this->stops.size() < 2, WID_RT_PREVIOUS, WID_RT_NEXT);
		this->SetWidgetDisabledState(WID_RT_GO, empty || this->stops[this->current].order == v->cur_real_order_index || !GoToStop(v, this->stops[this->current], true));
		this->SetWidgetDisabledState(WID_RT_DIRECT, empty || !own);
		this->SetWidgetLoweredState(WID_RT_DIRECT, !empty && IsDirectRoute(v));
		this->SetWidgetDisabledState(WID_RT_SERVICE, empty || !own || this->stops[this->current].depot);
		this->SetWidgetLoweredState(WID_RT_SERVICE, !empty && !this->stops[this->current].depot && GetServiceAfter(v, this->stops[this->current]).has_value());
	}

	/** Show the way on the map. */
	void UpdateMap(const Train *v)
	{
		std::map<TileIndex, bool> tiles;
		std::vector<TileIndex> pins;
		for (TileIndex tile : GetRouteWay(v)) tiles[tile] = false;
		for (const RouteStop &stop : this->stops) {
			if (stop.tile != INVALID_TILE) tiles[stop.tile] = true;
		}
		if (!this->stops.empty() && this->stops[this->current].tile != INVALID_TILE) pins.push_back(this->stops[this->current].tile);
		SetViewportPlannedTiles(std::move(tiles), {}, std::move(pins));
	}

	/** Move the map to the stop. */
	void GoTo()
	{
		if (!this->stops.empty() && this->stops[this->current].tile != INVALID_TILE) ScrollMainWindowToTile(this->stops[this->current].tile);
	}

	std::string GetWidgetString(WidgetID widget, StringID stringid) const override
	{
		if (widget != WID_RT_CAPTION || this->GetTrain() == nullptr) return this->Window::GetWidgetString(widget, stringid);
		return GetString(STR_ROUTE_CAPTION, this->train);
	}

	void UpdateWidgetSize(WidgetID widget, Dimension &size, [[maybe_unused]] const Dimension &padding, [[maybe_unused]] Dimension &fill, [[maybe_unused]] Dimension &resize) override
	{
		switch (widget) {
			case WID_RT_TEXT:
				size.width = std::min<uint>(ScaleGUITrad(280), _screen.width - TouchDp(24));
				size.height = std::max<uint>(GetStringHeight(this->text, size.width), 4 * GetCharacterHeight(FontSize::Normal));
				break;
			case WID_RT_PREVIOUS: case WID_RT_NEXT:
				size.width = std::max<uint>(size.width, TouchDp(56));
				size.height = std::max<uint>(size.height, TouchDp(36));
				break;
			case WID_RT_GO: case WID_RT_DIRECT: case WID_RT_SERVICE: case WID_RT_ORDERS:
				size.height = std::max<uint>(size.height, TouchDp(36));
				break;
		}
	}

	void DrawWidget(const Rect &r, WidgetID widget) const override
	{
		if (widget == WID_RT_TEXT) DrawStringMultiLine(r, this->text, TextColour::Black);
	}

	void OnClick([[maybe_unused]] Point pt, WidgetID widget, [[maybe_unused]] int click_count) override
	{
		const Train *v = this->GetTrain();
		if (v == nullptr) return;
		/* The orders may have changed since the last look. */
		this->Refresh();
		if (this->stops.empty()) return;
		const RouteStop stop = this->stops[this->current];
		this->no_depot = false;
		switch (widget) {
			case WID_RT_PREVIOUS: case WID_RT_NEXT:
				this->current = (this->current + (widget == WID_RT_NEXT ? 1 : this->stops.size() - 1)) % this->stops.size();
				this->UpdateMap(v);
				this->GoTo();
				break;

			case WID_RT_GO: GoToStop(v, stop, false); break;
			case WID_RT_DIRECT: SetDirectRoute(v, !IsDirectRoute(v)); break;

			case WID_RT_SERVICE: {
				bool service = !GetServiceAfter(v, stop).has_value();
				this->no_depot = service && FindDepotAfter(v, stop) == DepotID::Invalid();
				if (!this->no_depot) SetServiceAfter(v, stop, service);
				break;
			}

			case WID_RT_ORDERS: ShowOrdersWindow(v); break;
			default: return;
		}
		this->Refresh();
	}

	/** Look again, because the game goes on. */
	void Refresh()
	{
		const Train *v = this->GetTrain();
		if (v == nullptr) {
			this->Close();
			return;
		}
		std::vector<RouteStop> now = GetRouteStops(v);
		bool same = std::ranges::equal(now, this->stops, [](const RouteStop &a, const RouteStop &b) { return a.order == b.order && a.station == b.station && a.tile == b.tile; });
		if (!same) {
			/* Stay at the same place if it still exists. */
			std::optional<RouteStop> shown;
			if (!this->stops.empty()) shown = this->stops[this->current];
			this->stops = std::move(now);
			if (this->current >= this->stops.size()) this->current = 0;
			if (shown.has_value() && !this->stops.empty() && (this->stops[this->current].station != shown->station || this->stops[this->current].tile != shown->tile)) {
				auto it = std::ranges::find_if(this->stops, [&](const RouteStop &stop) { return stop.station == shown->station && stop.tile == shown->tile; });
				if (it != this->stops.end()) this->current = it - this->stops.begin();
			}
			this->UpdateMap(v);
		}
		std::string old_text = std::move(this->text);
		this->text = this->GetText(v);
		this->UpdateButtons(v);
		if (std::ranges::count(old_text, '\n') != std::ranges::count(this->text, '\n') || this->text.size() > old_text.size() + 5) this->ReInit();
		this->SetDirty();
	}

	const IntervalTimer<TimerWindow> refresh_interval = {std::chrono::milliseconds(500), [this](auto) {
		this->Refresh();
	}};
};

static constexpr std::initializer_list<NWidgetPart> _nested_route_widgets = {
	NWidget(NWID_HORIZONTAL),
		NWidget(WWT_CLOSEBOX, Colours::Grey),
		NWidget(WWT_CAPTION, Colours::Grey, WID_RT_CAPTION), SetToolTip(STR_TOOLTIP_WINDOW_TITLE_DRAG_THIS),
		NWidget(WWT_STICKYBOX, Colours::Grey),
	EndContainer(),
	NWidget(WWT_PANEL, Colours::Grey), SetFill(1, 1),
		NWidget(WWT_EMPTY, Colours::Invalid, WID_RT_TEXT), SetFill(1, 1), SetPadding(WidgetDimensions::unscaled.picker),
	EndContainer(),
	NWidget(NWID_HORIZONTAL),
		NWidget(WWT_PUSHTXTBTN, Colours::Grey, WID_RT_PREVIOUS), SetStringTip(STR_ROUTE_PREVIOUS, STR_ROUTE_PREVIOUS_TOOLTIP),
		NWidget(WWT_PUSHTXTBTN, Colours::Grey, WID_RT_GO), SetFill(1, 0), SetStringTip(STR_ROUTE_GO, STR_ROUTE_GO_TOOLTIP),
		NWidget(WWT_PUSHTXTBTN, Colours::Grey, WID_RT_NEXT), SetStringTip(STR_ROUTE_NEXT_STOP, STR_ROUTE_NEXT_STOP_TOOLTIP),
	EndContainer(),
	NWidget(NWID_HORIZONTAL),
		NWidget(WWT_TEXTBTN, Colours::Grey, WID_RT_DIRECT), SetFill(1, 0), SetStringTip(STR_ROUTE_DIRECT, STR_ROUTE_DIRECT_TOOLTIP),
		NWidget(WWT_TEXTBTN, Colours::Grey, WID_RT_SERVICE), SetFill(1, 0), SetStringTip(STR_ROUTE_SERVICE, STR_ROUTE_SERVICE_TOOLTIP),
		NWidget(WWT_PUSHTXTBTN, Colours::Grey, WID_RT_ORDERS), SetFill(1, 0), SetStringTip(STR_TROUBLE_ORDERS, STR_TROUBLE_OPEN_TOOLTIP),
	EndContainer(),
};

/** Window definition for a route. */
static WindowDesc _route_desc(
	WindowPosition::Automatic, "train_route", 0, 0,
	WindowClass::Trouble, WindowClass::None,
	{},
	_nested_route_widgets
);

/** Show the stops of a train. */
void ShowRouteWindow(VehicleID train)
{
	const Train *v = Train::GetIfValid(train);
	if (v == nullptr || !v->IsFrontEngine()) return;
	/* These show something else on the map. */
	CloseWindowByClass(WindowClass::TrainPlanner);
	CloseWindowByClass(WindowClass::Trouble);
	if (UsePhoneInterface()) CloseWindowById(WindowClass::News, 0);
	/* With a wide screen the list would push this over the middle of the map, which is what it is about. */
	if (UsePhoneInterface() && _screen.width > _screen.height) CloseWindowByClass(WindowClass::Advisor);
	new RouteWindow(_route_desc, v);
}
