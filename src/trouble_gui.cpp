/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

/** @file trouble_gui.cpp Shows what is wrong with trains and stations. */

#include "stdafx.h"

#include "trouble_gui.h"

#include "advisor_gui.h"
#include "cargotype.h"
#include "company_base.h"
#include "company_func.h"
#include "gfx_func.h"
#include "gui.h"
#include "settings_type.h"
#include "station_base.h"
#include "strings_func.h"
#include "timer/timer.h"
#include "timer/timer_window.h"
#include "touch_func.h"
#include "train.h"
#include "train_planner_gui.h"
#include "trouble.h"
#include "vehicle_gui.h"
#include "video/video_driver.hpp"
#include "viewport_func.h"
#include "window_func.h"
#include "window_gui.h"
#include "zoom_func.h"

#include "widgets/trouble_widget.h"

#include "table/strings.h"

#include "safeguards.h"

static constexpr size_t MAX_MARKS = 10; ///< More marks than this only confuse.
static constexpr int ROUND_PAUSE = 20; ///< Number of times to skip #_trouble_timer after everything was looked at.

/** Look for problems, a little at a time. */
static const IntervalTimer<TimerWindow> _trouble_timer = {std::chrono::milliseconds(100), [](auto) {
	static int pause = 0;
	if (_game_mode != GameMode::Normal || !Company::IsValidID(_local_company) || !VideoDriver::GetInstance()->HasGUI()) return;
	if (pause > 0) {
		pause--;
		return;
	}
	if (UpdateTroubles(_local_company, false)) pause = ROUND_PAUSE;
}};

/** Get what to mark on the map, worst first. */
std::span<const Trouble> GetTroubleMarks()
{
	if (!_settings_client.gui.trouble_marks) return {};
	std::span<const Trouble> troubles = GetTroubles();
	/* Those without a mark are the least important ones. */
	size_t count = 0;
	while (count < troubles.size() && count < MAX_MARKS && troubles[count].mark) count++;
	return troubles.first(count);
}

/** Get the name of the place a train can't reach. */
static std::string GetGoalName(const Trouble &trouble)
{
	if (const BaseStation *st = BaseStation::GetIfValid(trouble.station); st != nullptr) return std::string{st->GetCachedName()};
	return GetString(STR_TROUBLE_DEPOT);
}

/** Tell the reason, in one or two sentences. */
static std::string GetReason(const Trouble &t)
{
	switch (t.kind) {
		case TroubleKind::None: return GetString(STR_TROUBLE_NONE);
		case TroubleKind::Waiting: return GetString(STR_TROUBLE_WAITING, t.cause);
		case TroubleKind::Unclear: return GetString(STR_TROUBLE_UNCLEAR, t.cause, GetGoalName(t));
		case TroubleKind::Stopped: return GetString(STR_TROUBLE_STOPPED, t.cause);
		case TroubleKind::InDepot: return GetString(STR_TROUBLE_IN_DEPOT, t.cause);
		case TroubleKind::Crashed: return GetString(STR_TROUBLE_CRASHED, t.cause);
		case TroubleKind::BrokenDown: return GetString(STR_TROUBLE_BROKEN_DOWN, t.cause);
		case TroubleKind::NoPower: return GetString(STR_TROUBLE_NO_POWER, t.cause);
		case TroubleKind::FullLoad: return GetString(STR_TROUBLE_FULL_LOAD, t.cause, GetGoalName(t), t.cargo != INVALID_CARGO ? CargoSpec::Get(t.cargo)->name : STR_EMPTY, t.amount, t.capacity);
		case TroubleKind::Circle: return GetString(t.turn != VehicleID::Invalid() ? STR_TROUBLE_CIRCLE_TURN : STR_TROUBLE_CIRCLE, t.cause, std::max<size_t>(t.held_up.size(), 2) - 1, t.turn);
		case TroubleKind::Platforms: return GetString(STR_TROUBLE_PLATFORMS, GetGoalName(t));
		case TroubleKind::FewOrders: return GetString(STR_TROUBLE_FEW_ORDERS, t.cause);
		case TroubleKind::BadOrder: return GetString(STR_TROUBLE_BAD_ORDER, t.cause, GetGoalName(t));
		case TroubleKind::Gap: return GetString(STR_TROUBLE_GAP, t.cause, GetGoalName(t));
		case TroubleKind::OneWay: return GetString(STR_TROUBLE_ONE_WAY, t.cause, GetGoalName(t));
		case TroubleKind::WrongTrack: return GetString(STR_TROUBLE_WRONG_TRACK, t.cause, GetGoalName(t));
		case TroubleKind::Lost: return GetString(STR_TROUBLE_LOST, t.cause, GetGoalName(t));
		case TroubleKind::Unreliable: return GetString(STR_TROUBLE_UNRELIABLE, t.cause);
		case TroubleKind::Old: return GetString(STR_TROUBLE_OLD, t.cause);
		case TroubleKind::Unserved: return GetString(STR_TROUBLE_UNSERVED, GetGoalName(t), t.cargo, t.amount);
		default: break;
	}

	const Train *v = Train::GetIfValid(t.train);
	std::string text = GetString(STR_TROUBLE_LOSES, t.train, v != nullptr ? -v->GetDisplayProfitLastYear() : Money{0});
	StringID why = STR_TROUBLE_LOSES_UNKNOWN;
	switch (t.kind) {
		case TroubleKind::LosesWaiting: why = STR_TROUBLE_LOSES_WAITING; break;
		case TroubleKind::LosesEmpty: why = STR_TROUBLE_LOSES_EMPTY; break;
		case TroubleKind::LosesShort: why = STR_TROUBLE_LOSES_SHORT; break;
		case TroubleKind::LosesStanding: why = STR_TROUBLE_LOSES_STANDING; break;
		default: break;
	}
	return text + " " + GetString(why, t.amount);
}

/**
 * Describe what is wrong.
 * @param trouble What is wrong.
 * @return Some sentences.
 */
std::string GetTroubleText(const Trouble &trouble)
{
	const bool other = trouble.cause != trouble.train && trouble.train != VehicleID::Invalid();
	/* How long a train has been in a depot does not tell anything. */
	const bool days = trouble.days >= 5 && trouble.kind != TroubleKind::InDepot && trouble.kind != TroubleKind::None;
	std::string text;
	if (other && days) text = GetString(STR_TROUBLE_DAYS, trouble.train, trouble.days) + " ";
	if (other && trouble.kind != TroubleKind::Circle && trouble.kind != TroubleKind::Waiting && trouble.kind != TroubleKind::Unclear) text += GetString(STR_TROUBLE_IN_THE_WAY, trouble.cause) + " ";
	text += GetReason(trouble);
	if (!other && days) text += " " + GetString(STR_TROUBLE_DAYS_ITSELF, trouble.days);
	if (trouble.held_up.size() >= 2 && trouble.kind != TroubleKind::Circle) text += " " + GetString(STR_TROUBLE_HELD_UP, trouble.held_up.size());
	return text;
}

/** What the last button does. */
enum class TroubleOpen : uint8_t { Orders, NewTrain, Report, Train };

/** Window that shows what is wrong with a train or a station, and what may help. */
struct TroubleWindow : Window {
	std::variant<VehicleID, StationID> subject; ///< What this is about.
	Trouble trouble{}; ///< What is wrong.
	std::string text; ///< The description.
	std::optional<TroubleRemedy> remedy; ///< What may help.
	bool at_place = true; ///< Whether the map shows the reason, instead of the train.
	bool had_trouble = false; ///< Whether there was anything wrong since the window was opened.

	TroubleWindow(WindowDesc &desc, std::variant<VehicleID, StationID> subject) : Window(desc), subject(subject)
	{
		this->Look();
		this->CreateNestedTree();
		this->UpdateButtons();
		this->FinishInitNested(0);
		this->UpdateMap();
		this->GoTo(true);
	}

	void Close([[maybe_unused]] int data = 0) override
	{
		SetViewportPlannedTiles({});
		this->Window::Close();
	}

	/** Whether the train or the station still exists. */
	bool IsSubjectValid() const
	{
		if (const VehicleID *id = std::get_if<VehicleID>(&this->subject); id != nullptr) {
			const Train *v = Train::GetIfValid(*id);
			return v != nullptr && v->IsFrontEngine();
		}
		return Station::IsValidID(std::get<StationID>(this->subject));
	}

	/** Find out what is wrong now. */
	void Look()
	{
		if (const VehicleID *id = std::get_if<VehicleID>(&this->subject); id != nullptr) {
			this->trouble = FindTrouble(*id);
			/* Others that wait for the same reason are only known after looking at all trains. */
			for (const Trouble &t : GetTroubles()) {
				if (t.kind != this->trouble.kind || t.cause != this->trouble.cause || t.held_up.size() <= this->trouble.held_up.size()) continue;
				this->trouble.held_up = t.held_up;
			}
		} else {
			this->trouble = FindTrouble(std::get<StationID>(this->subject));
		}
		this->remedy = GetRemedy(this->trouble);
		bool fine = this->trouble.kind == TroubleKind::None;
		this->text = fine && this->had_trouble ? GetString(STR_TROUBLE_SOLVED) : GetTroubleText(this->trouble);
		if (!fine && this->trouble.kind != TroubleKind::Waiting) this->had_trouble = true;
	}

	/** Get what the last button does. */
	TroubleOpen GetOpen() const
	{
		if (std::holds_alternative<StationID>(this->subject)) return this->trouble.kind == TroubleKind::Unserved ? TroubleOpen::NewTrain : TroubleOpen::Report;
		switch (this->trouble.kind) {
			case TroubleKind::FullLoad: case TroubleKind::FewOrders: case TroubleKind::BadOrder: case TroubleKind::Circle:
			case TroubleKind::LosesWaiting: case TroubleKind::LosesShort: case TroubleKind::LosesStanding: case TroubleKind::Loses:
				return TroubleOpen::Orders;
			case TroubleKind::Old: case TroubleKind::LosesEmpty:
				return TroubleOpen::NewTrain;
			default:
				return TroubleOpen::Train;
		}
	}

	/** Make the buttons show what is possible. */
	void UpdateButtons()
	{
		static constexpr StringID REMEDIES[] = {STR_TROUBLE_START, STR_TROUBLE_LEAVE, STR_TROUBLE_TURN, STR_TROUBLE_SERVICE, STR_TROUBLE_SEND_TO_DEPOT};
		static constexpr StringID REMEDY_TOOLTIPS[] = {STR_TROUBLE_START_TOOLTIP, STR_TROUBLE_LEAVE_TOOLTIP, STR_TROUBLE_TURN_TOOLTIP, STR_TROUBLE_SERVICE_TOOLTIP, STR_TROUBLE_SEND_TO_DEPOT_TOOLTIP};
		static constexpr StringID OPENS[] = {STR_TROUBLE_ORDERS, STR_TROUBLE_NEW_TRAIN, STR_TROUBLE_REPORT, STR_TROUBLE_TRAIN};
		this->GetWidget<NWidgetStacked>(WID_TR_REMEDY_SEL)->SetDisplayedPlane(this->remedy.has_value() ? 0 : SZSP_NONE);
		if (this->remedy.has_value()) this->GetWidget<NWidgetCore>(WID_TR_REMEDY)->SetStringTip(REMEDIES[to_underlying(*this->remedy)], REMEDY_TOOLTIPS[to_underlying(*this->remedy)]);
		this->GetWidget<NWidgetCore>(WID_TR_SHOW)->SetStringTip(this->at_place ? STR_TROUBLE_SHOW_TRAIN : STR_TROUBLE_SHOW_PLACE, STR_TROUBLE_SHOW_TOOLTIP);
		this->GetWidget<NWidgetCore>(WID_TR_OPEN)->SetStringTip(OPENS[to_underlying(this->GetOpen())], STR_TROUBLE_OPEN_TOOLTIP);
	}

	/** Show the way and the reason on the map. */
	void UpdateMap()
	{
		std::map<TileIndex, bool> tiles;
		std::vector<TileIndex> pins;
		for (TileIndex tile : this->trouble.way) tiles[tile] = false;
		if (this->trouble.kind != TroubleKind::None && this->trouble.place != INVALID_TILE) {
			tiles[this->trouble.place] = true;
			/* Trains have a mark already. */
			const Train *v = Train::GetIfValid(this->trouble.cause);
			if (v == nullptr || v->GetMovingFront()->tile != this->trouble.place) pins.push_back(this->trouble.place);
		}
		SetViewportPlannedTiles(std::move(tiles), {}, std::move(pins));
	}

	/**
	 * Move the map.
	 * @param place Whether to go to the reason, or to the train.
	 */
	void GoTo(bool place)
	{
		this->at_place = place;
		const Train *v = Train::GetIfValid(this->trouble.train);
		if (place && this->trouble.place != INVALID_TILE) {
			ScrollMainWindowToTile(this->trouble.place);
		} else if (v != nullptr) {
			ScrollMainWindowTo(v->x_pos, v->y_pos, v->z_pos);
		}
	}

	std::string GetWidgetString(WidgetID widget, StringID stringid) const override
	{
		if (widget != WID_TR_CAPTION || !this->IsSubjectValid()) return this->Window::GetWidgetString(widget, stringid);
		if (const VehicleID *id = std::get_if<VehicleID>(&this->subject); id != nullptr) return GetString(STR_TROUBLE_CAPTION_TRAIN, *id);
		return GetString(STR_TROUBLE_CAPTION_STATION, std::get<StationID>(this->subject));
	}

	void UpdateWidgetSize(WidgetID widget, Dimension &size, [[maybe_unused]] const Dimension &padding, [[maybe_unused]] Dimension &fill, [[maybe_unused]] Dimension &resize) override
	{
		switch (widget) {
			case WID_TR_TEXT:
				size.width = std::min<uint>(ScaleGUITrad(280), _screen.width - TouchDp(24));
				size.height = std::max<uint>(GetStringHeight(this->text, size.width), 3 * GetCharacterHeight(FontSize::Normal));
				break;
			case WID_TR_REMEDY: case WID_TR_SHOW: case WID_TR_OPEN:
				size.height = std::max<uint>(size.height, TouchDp(36));
				break;
		}
	}

	void DrawWidget(const Rect &r, WidgetID widget) const override
	{
		if (widget == WID_TR_TEXT) DrawStringMultiLine(r, this->text, TextColour::Black);
	}

	void OnClick([[maybe_unused]] Point pt, WidgetID widget, [[maybe_unused]] int click_count) override
	{
		if (!this->IsSubjectValid()) return;
		switch (widget) {
			case WID_TR_REMEDY:
				/* The game went on since the button was drawn. */
				if (this->remedy.has_value() && GetRemedy(this->trouble) == this->remedy) ApplyRemedy(this->trouble, *this->remedy);
				this->Refresh();
				break;

			case WID_TR_SHOW:
				this->GoTo(!this->at_place);
				this->UpdateButtons();
				this->SetDirty();
				break;

			case WID_TR_OPEN: {
				const Train *v = Train::GetIfValid(this->trouble.cause);
				switch (this->GetOpen()) {
					case TroubleOpen::Orders: if (v != nullptr) ShowOrdersWindow(v); break;
					case TroubleOpen::Train: if (v != nullptr) ShowVehicleViewWindow(v); break;
					case TroubleOpen::Report: ShowStationReport(std::get<StationID>(this->subject)); break;
					case TroubleOpen::NewTrain: {
						TileIndex tile = v != nullptr ? v->tile : INVALID_TILE;
						if (const Station *st = Station::GetIfValid(this->trouble.station); v == nullptr && st != nullptr) tile = st->train_station.tile;
						/* This closes the window. */
						ShowTrainPlanner(tile);
						return;
					}
				}
				break;
			}
		}
	}

	/** Look again, because the game goes on. */
	void Refresh()
	{
		if (!this->IsSubjectValid()) {
			this->Close();
			return;
		}
		std::string old_text = std::move(this->text);
		std::optional<TroubleRemedy> old_remedy = this->remedy;
		TroubleOpen old_open = this->GetOpen();
		std::vector<TileIndex> old_way = this->trouble.way;
		TileIndex old_place = this->trouble.place;
		this->Look();
		if (this->trouble.way != old_way || this->trouble.place != old_place) this->UpdateMap();
		if (this->text == old_text && this->remedy == old_remedy && this->GetOpen() == old_open) return;
		this->UpdateButtons();
		this->ReInit();
	}

	const IntervalTimer<TimerWindow> refresh_interval = {std::chrono::seconds(1), [this](auto) {
		this->Refresh();
	}};
};

static constexpr std::initializer_list<NWidgetPart> _nested_trouble_widgets = {
	NWidget(NWID_HORIZONTAL),
		NWidget(WWT_CLOSEBOX, Colours::Grey),
		NWidget(WWT_CAPTION, Colours::Grey, WID_TR_CAPTION), SetToolTip(STR_TOOLTIP_WINDOW_TITLE_DRAG_THIS),
		NWidget(WWT_STICKYBOX, Colours::Grey),
	EndContainer(),
	NWidget(WWT_PANEL, Colours::Grey), SetFill(1, 1),
		NWidget(WWT_EMPTY, Colours::Invalid, WID_TR_TEXT), SetFill(1, 1), SetPadding(WidgetDimensions::unscaled.picker),
	EndContainer(),
	NWidget(NWID_HORIZONTAL),
		NWidget(NWID_SELECTION, Colours::Invalid, WID_TR_REMEDY_SEL),
			NWidget(WWT_PUSHTXTBTN, Colours::Grey, WID_TR_REMEDY), SetFill(1, 0),
		EndContainer(),
		NWidget(WWT_PUSHTXTBTN, Colours::Grey, WID_TR_SHOW), SetFill(1, 0),
		NWidget(WWT_PUSHTXTBTN, Colours::Grey, WID_TR_OPEN), SetFill(1, 0),
	EndContainer(),
};

/** Window definition for what is wrong. */
static WindowDesc _trouble_desc(
	WindowPosition::Automatic, "trouble", 0, 0,
	WindowClass::Trouble, WindowClass::None,
	{},
	_nested_trouble_widgets
);

/** Show what is wrong with a train or a station. */
static void ShowTrouble(std::variant<VehicleID, StationID> subject)
{
	/* These show something else on the map. */
	CloseWindowByClass(WindowClass::TrainPlanner);
	CloseWindowByClass(WindowClass::Trouble);
	if (UsePhoneInterface()) CloseWindowById(WindowClass::News, 0);
	/* With a wide screen the list would push this over the middle of the map, which is what it is about. */
	if (UsePhoneInterface() && _screen.width > _screen.height) CloseWindowByClass(WindowClass::Advisor);
	new TroubleWindow(_trouble_desc, subject);
}

/** Show what is wrong with a train. */
void ShowTroubleWindow(VehicleID train)
{
	const Train *v = Train::GetIfValid(train);
	if (v != nullptr && v->IsFrontEngine()) ShowTrouble(train);
}

/** Show what is wrong with a station. */
void ShowTroubleWindow(StationID station)
{
	if (Station::IsValidID(station)) ShowTrouble(station);
}
