/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

/** @file first_game.cpp The guided first game: a card that explains playing step by step. */

#include "stdafx.h"

#include <utility>

#include "first_game.h"
#include "command_func.h"
#include "company_base.h"
#include "company_func.h"
#include "error.h"
#include "fileio_func.h"
#include "gfx_func.h"
#include "industry.h"
#include "map_func.h"
#include "misc_cmd.h"
#include "network/network.h"
#include "openttd.h"
#include "route_planner.h"
#include "route_planner_gui.h"
#include "saveload/saveload_func.h"
#include "settings_type.h"
#include "sound_func.h"
#include "strings_func.h"
#include "timer/timer.h"
#include "timer/timer_window.h"
#include "touch_dock.h"
#include "touch_draw.h"
#include "touch_func.h"
#include "town.h"
#include "train.h"
#include "train_planner_build.h"
#include "train_route.h"
#include "view3d.h"
#include "viewport_func.h"
#include "window_func.h"
#include "window_gui.h"

#include "widgets/route_planner_widget.h"
#include "widgets/touch_widget.h"

#include "table/strings.h"

#include "safeguards.h"

/* The map that comes with the game, media/baseset/first_game.dat. */
static constexpr std::string_view FIRST_GAME_FILE = "first_game.dat"; ///< Its name.
static constexpr uint32_t FIRST_GAME_SEED = 465; ///< How it is recognised.
static constexpr IndustryID FIRST_GAME_MINE{38}; ///< Where to load coal.
static constexpr IndustryID FIRST_GAME_PLANT{37}; ///< Where to deliver it.
static constexpr TownID FIRST_GAME_TOWNS[] = {TownID{6}, TownID{0}}; ///< For the second line.

/** The cards. What the player has reached is kept in the settings as a number, so only add new ones at the end. */
enum class FirstGameStep : uint8_t {
	Look, ///< Move and zoom the map.
	Build, ///< Build the first line; there is a card for each part of this.
	Earn, ///< Wait for the first money.
	Second, ///< Build another line.
	Tips, ///< Look at the suggestions.
	End, ///< Nothing more to do.
	Done, ///< There is no card anymore.
};

/** The parts of building a line. */
enum class FirstGamePart : uint8_t {
	Menu, ///< Open the menu.
	Route, ///< Choose the button for a new route.
	From, ///< Choose where to load.
	To, ///< Choose where to deliver.
	Plan, ///< Look at the plan, and build it.
	Money, ///< The same, but it is too expensive.
	Work, ///< Wait until it is built.
};

static bool _first_game_starting = false; ///< Whether the player has just begun; the map may not be there yet.
static std::vector<TileIndex> _first_game_pins; ///< Places to touch.
static FirstGameHint _first_game_hint = FirstGameHint::None; ///< What to touch.
static bool _first_game_bright = false; ///< Whether that is bright now.

/** Get the step the player has reached. */
static FirstGameStep GetStep()
{
	return static_cast<FirstGameStep>(std::min(_settings_client.gui.first_game_step, to_underlying(FirstGameStep::Done)));
}

/** Whether this is the guided game, and it is not over. */
static bool IsFirstGame()
{
	return _game_mode == GameMode::Normal && !_networking && _touch.ui && _settings_game.game_creation.generation_seed == FIRST_GAME_SEED &&
			GetStep() != FirstGameStep::Done && Company::IsValidID(_local_company);
}

/** Load the map of the guided game, and begin with the first card. */
void StartFirstGame()
{
	std::string name = FioFindFullPath(Subdirectory::Baseset, FIRST_GAME_FILE);
	if (name.empty()) {
		ShowErrorMessage(GetEncodedString(STR_FIRST_GAME_MISSING), {}, WarningLevel::Error);
		return;
	}
	_file_to_saveload.name = std::move(name);
	_file_to_saveload.title = GetEncodedString(STR_INTRO_FIRST_GAME);
	_file_to_saveload.SetMode({AbstractFileType::Savegame, DetailedFileType::GameFile});
	_settings_client.gui.first_game_step = to_underlying(FirstGameStep::Look);
	_first_game_starting = true;
	_switch_mode = SwitchMode::LoadGame;
}

/** Whether something is to be shown bright now, because the card talks about it. */
bool HasFirstGameHint(FirstGameHint hint)
{
	return _first_game_bright && _first_game_hint == hint;
}

/** Get the places to touch. */
std::span<const TileIndex> GetFirstGamePins()
{
	return _first_game_pins;
}

/** Whether a town is one of the places to touch. */
bool IsFirstGamePinTown(TownID town)
{
	return std::ranges::any_of(_first_game_pins, [town](TileIndex tile) { return IsTileType(tile, TileType::House) && GetTownIndex(tile) == town; });
}

/** Get what to write at a place to touch. */
std::string GetFirstGamePinName(TileIndex tile)
{
	if (IsTileType(tile, TileType::House)) return GetString(STR_FIRST_GAME_PIN_TOWN, GetTownIndex(tile));
	if (!IsTileType(tile, TileType::Industry)) return {};
	return GetString(GetIndustryIndex(tile) == FIRST_GAME_MINE ? STR_FIRST_GAME_PIN_MINE : STR_FIRST_GAME_PIN_PLANT);
}

/** Get a tile of an industry, near its middle. */
static TileIndex GetIndustryPin(IndustryID id)
{
	const Industry *ind = Industry::GetIfValid(id);
	if (ind == nullptr) return INVALID_TILE;
	TileIndex middle = ind->location.GetCentreTile(), best = INVALID_TILE;
	for (TileIndex tile : ind->location) {
		if (!ind->TileBelongsToIndustry(tile)) continue;
		if (best == INVALID_TILE || DistanceManhattan(tile, middle) < DistanceManhattan(best, middle)) best = tile;
	}
	return best;
}

/** The card. It goes on by itself when the player has done what it says. */
struct FirstGameWindow : Window {
	static constexpr uint WIDTH_DP = 330; ///< Width when the phone is held sideways.
	static constexpr uint BUTTON_DP = 38; ///< Height of the button.

	FirstGameStep step = GetStep(); ///< The step that is shown.
	std::optional<FirstGamePart> part{}; ///< The part of it, while a line is being built.
	std::string text; ///< What it says.
	size_t lines_before = CountLines(); ///< Number of lines without the one that is to be built now.
	uint corner = 0; ///< Where it is.
	Rect button{}; ///< Goes on.
	Rect cross{}; ///< Ends the tutorial.

	std::optional<Camera3D> camera_before{}; ///< The map when it was shown first, in 3D.
	Point scroll_before{}; ///< The same in 2D.
	ZoomLevel zoom_before{}; ///< The same in 2D.

	FirstGameWindow(WindowDesc &desc) : Window(desc)
	{
		this->text = this->GetText();
		this->InitNested(FIRST_GAME_WINDOW);
		this->flags.Reset(WindowFlag::WhiteBorder);
		this->Update();
		this->Position();
	}

	void Close([[maybe_unused]] int data = 0) override
	{
		SetHint(FirstGameHint::None);
		SetPins({});
		this->Window::Close();
	}

	/** Change what is bright. */
	static void SetHint(FirstGameHint hint)
	{
		if (hint == _first_game_hint) return;
		FirstGameHint old = std::exchange(_first_game_hint, hint);
		ShowHint(old);
	}

	/** Draw something that is bright, or was. */
	static void ShowHint(FirstGameHint hint)
	{
		if (hint == FirstGameHint::Build) {
			if (Window *w = FindWindowById(WindowClass::TrainPlanner, ROUTE_PLANNER_NUMBER); w != nullptr) {
				w->SetWidgetLoweredState(WID_RP_BUILD, HasFirstGameHint(hint));
				w->SetWidgetDirty(WID_RP_BUILD);
			}
			return;
		}
		SetWindowClassesDirty(WindowClass::TouchBar);
		SetWindowDirty(WindowClass::MainToolbar, 0);
	}

	/** Change which places are marked. */
	static void SetPins(std::vector<TileIndex> &&pins)
	{
		if (pins == _first_game_pins) return;
		_first_game_pins = std::move(pins);
		MarkWholeScreenDirty();
	}

	/** Whether the player has found out how to move and zoom the map. */
	bool HasLookedAround()
	{
		const Window *w = GetMainWindow();
		const Camera3D &c = _view3d.camera;
		if (!this->camera_before.has_value()) {
			this->camera_before = c;
			this->scroll_before = {w->viewport->scrollpos_x, w->viewport->scrollpos_y};
			this->zoom_before = w->viewport->zoom;
			return false;
		}
		if (IsMainView3D()) {
			const Camera3D &b = *this->camera_before;
			Vec3 way = c.target - b.target;
			bool zoomed = std::abs(c.distance / b.distance - 1) > 0.15f, turned = std::abs(c.yaw - b.yaw) > 0.2f;
			return way.Dot(way) > 9 && (zoomed || turned);
		}
		return w->viewport->zoom != this->zoom_before && (w->viewport->scrollpos_x != this->scroll_before.x || w->viewport->scrollpos_y != this->scroll_before.y);
	}

	/** Get how far the player is with building a line. */
	static FirstGamePart GetPart()
	{
		std::optional<RoutePlannerStatus> planner = GetRoutePlannerStatus();
		if (!planner.has_value()) return HasTouchSheetItem(STR_DOCK_NEW_ROUTE) ? FirstGamePart::Route : FirstGamePart::Menu;
		if (planner->building) return FirstGamePart::Work;
		if (planner->from == INVALID_TILE) return FirstGamePart::From;
		if (planner->to == INVALID_TILE) return FirstGamePart::To;
		return planner->price > GetAvailableMoney(_local_company) ? FirstGamePart::Money : FirstGamePart::Plan;
	}

	/** Get the town where the planned line begins, if it is one. */
	static TownID GetFirstTown()
	{
		std::optional<RoutePlannerStatus> planner = GetRoutePlannerStatus();
		if (!planner.has_value() || planner->from == INVALID_TILE || !IsTileType(planner->from, TileType::House)) return TownID::Invalid();
		return GetTownIndex(planner->from);
	}

	/** Count the lines with a train that has left the depot. */
	static size_t CountLines()
	{
		return std::ranges::count_if(GetTrainRoutes(_local_company), [](const TrainRoute &route) {
			return std::ranges::any_of(route.trains, [](VehicleID id) {
				const Train *v = Train::GetIfValid(id);
				return v != nullptr && !v->IsStoppedInDepot();
			});
		});
	}

	/** Whether anything was ever delivered. */
	static bool HasDelivered()
	{
		const Company *c = Company::Get(_local_company);
		auto any = [](const auto &economy) { return economy.delivered_cargo.template GetSum<OverflowSafeInt64>() > 0; };
		return any(c->cur_economy) || std::ranges::any_of(c->old_economy, any);
	}

	/** Find out what the player has done. */
	void Update()
	{
		FirstGameStep old_step = this->step;
		std::optional<FirstGamePart> old_part = this->part;
		if (this->step == FirstGameStep::Look && (this->HasLookedAround() || GetPart() != FirstGamePart::Menu)) this->step = FirstGameStep::Build;
		if (this->step <= FirstGameStep::Build && !GetRoutePlannerStatus().has_value() && CountLines() >= 1) this->step = FirstGameStep::Earn;
		if (this->step == FirstGameStep::Earn && HasDelivered()) {
			this->step = FirstGameStep::Second;
			/* While reading and choosing, years would go by. */
			if (_game_speed != 100) ChangeGameSpeed(false);
		}
		if (this->step < FirstGameStep::Second || old_step < FirstGameStep::Second) this->lines_before = CountLines();
		if (this->step == FirstGameStep::Second && !GetRoutePlannerStatus().has_value() && CountLines() > this->lines_before) this->step = FirstGameStep::Tips;
		if (this->step == FirstGameStep::Tips && FindWindowById(WindowClass::Advisor, 0) != nullptr) this->step = FirstGameStep::End;

		this->part.reset();
		if (this->step == FirstGameStep::Build || this->step == FirstGameStep::Second) this->part = GetPart();
		_settings_client.gui.first_game_step = to_underlying(this->step);

		FirstGameHint hint = FirstGameHint::None;
		if (this->step == FirstGameStep::Earn && _game_speed == 100) hint = FirstGameHint::Faster;
		if (this->step == FirstGameStep::Tips) hint = FirstGameHint::Tips;
		if (this->part == FirstGamePart::Menu) hint = FirstGameHint::BuildMenu;
		if (this->part == FirstGamePart::Route) hint = FirstGameHint::NewRoute;
		if (this->part == FirstGamePart::Plan) hint = FirstGameHint::Build;
		SetHint(hint);

		std::vector<TileIndex> pins;
		if (this->step == FirstGameStep::Second) {
			if (this->part == FirstGamePart::From || this->part == FirstGamePart::To) {
				for (TownID id : FIRST_GAME_TOWNS) {
					if (this->part == FirstGamePart::To && id == GetFirstTown()) continue;
					/* The middle of a town is a road. */
					if (const Town *t = Town::GetIfValid(id); t != nullptr) pins.push_back(RoutePlanner::FindPlace(t->xy, true));
				}
			}
		} else if (this->step <= FirstGameStep::Build) {
			if (this->part != FirstGamePart::To && this->part < FirstGamePart::Plan) pins.push_back(GetIndustryPin(FIRST_GAME_MINE));
			if (this->part < FirstGamePart::Plan) pins.push_back(GetIndustryPin(FIRST_GAME_PLANT));
		}
		std::erase(pins, INVALID_TILE);
		/* The window of the first train and the newspaper would hide the places to touch. */
		if (this->part != old_part && (this->part == FirstGamePart::Route || this->part == FirstGamePart::From || this->part == FirstGamePart::To)) {
			CloseWindowByClass(WindowClass::VehicleView);
			CloseWindowByClass(WindowClass::News);
		}
		/* Show what is to be touched next, but do not move the map later on. */
		bool pick = this->part == FirstGamePart::From || this->part == FirstGamePart::To;
		if (pick && !pins.empty() && (this->part != old_part || this->step != old_step)) ScrollMainWindowToTile(this->part == FirstGamePart::To ? pins.back() : pins.front());
		SetPins(std::move(pins));

		std::string now = this->GetText();
		if (now == this->text && this->step == old_step) return;
		this->text = std::move(now);
		this->Position();
	}

	/** Get what to say. */
	std::string GetText() const
	{
#ifdef __ANDROID__
		static constexpr bool fingers = true;
#else
		bool fingers = _touch.active;
#endif
		switch (this->step) {
			case FirstGameStep::Look: return GetString(fingers ? STR_FIRST_GAME_LOOK : STR_FIRST_GAME_LOOK_MOUSE);
			case FirstGameStep::Earn: return GetString(_game_speed == 100 ? STR_FIRST_GAME_EARN : STR_FIRST_GAME_EARN_FAST);
			case FirstGameStep::Tips: return GetString(STR_FIRST_GAME_TIPS);
			case FirstGameStep::End: return GetString(STR_FIRST_GAME_END);
			default: break;
		}
		bool second = this->step == FirstGameStep::Second;
		switch (this->part.value_or(FirstGamePart::Menu)) {
			case FirstGamePart::Menu: return second ? GetString(HasDelivered() ? STR_FIRST_GAME_SECOND_MENU : STR_FIRST_GAME_SECOND_MENU_SKIPPED, FIRST_GAME_TOWNS[0], FIRST_GAME_TOWNS[1]) : GetString(STR_FIRST_GAME_MENU);
			case FirstGamePart::Route: return GetString(STR_FIRST_GAME_ROUTE);
			case FirstGamePart::From: return second ? GetString(STR_FIRST_GAME_SECOND_FROM, FIRST_GAME_TOWNS[0]) : GetString(STR_FIRST_GAME_FROM);
			case FirstGamePart::To: return second ? GetString(STR_FIRST_GAME_SECOND_TO, FIRST_GAME_TOWNS[GetFirstTown() == FIRST_GAME_TOWNS[1] ? 0 : 1]) : GetString(STR_FIRST_GAME_TO);
			case FirstGamePart::Plan: return GetString(second ? STR_FIRST_GAME_SECOND_PLAN : STR_FIRST_GAME_PLAN);
			case FirstGamePart::Money: return GetString(STR_FIRST_GAME_MONEY);
			case FirstGamePart::Work: return GetString(STR_FIRST_GAME_WORK);
			default: NOT_REACHED();
		}
	}

	int GetWidth() const
	{
		int width = _screen.width - 2 * TouchDp(8);
		return _screen.width < _screen.height ? width : std::min<int>(width, TouchDp(WIDTH_DP));
	}

	void UpdateWidgetSize(WidgetID, Dimension &size, const Dimension &, Dimension &, Dimension &) override
	{
		int space = TouchDp(12);
		size.width = this->GetWidth();
		size.height = space + GetCharacterHeight(FontSize::Normal) + TouchDp(6) + GetStringHeight(this->text, size.width - 2 * space) + TouchDp(6 + BUTTON_DP + 8);
	}

	Point OnInitialPosition(int16_t, int16_t, int) override
	{
		return {static_cast<int>(TouchDp(8)), GetMainViewTop() + static_cast<int>(TouchDp(8))};
	}

	/** Put the card where it hides as little as possible. */
	void Position()
	{
		this->ReInit();
		this->Move();
	}

	/** Get the place in a corner. The first one is below the panels at the top. */
	Point GetCorner(uint corner) const
	{
		int margin = TouchDp(8);
		int top = GetMainViewTop() + margin, bottom = std::max(top, GetMainViewBottom() - margin - this->height);
		int right = _screen.width - margin - this->width;
		if (_screen.width > _screen.height) {
			if (const Window *dock = FindWindowById(WindowClass::TouchBar, 0); dock != nullptr) right = dock->left - margin - this->width;
		}
		return {(corner & 2) != 0 ? std::max(margin, right) : margin, (corner & 1) != 0 ? bottom : top};
	}

	/** Go to the corner where fewest of other windows are covered. */
	void Move()
	{
		auto covered = [this](Point pt) {
			int64_t sum = 0;
			for (const Window *w : Window::Iterate()) {
				if (w == this || w->window_class == WindowClass::MainWindow || w->window_class == WindowClass::ToolTips) continue;
				int64_t x = std::min(pt.x + this->width, w->left + w->width) - std::max(pt.x, w->left), y = std::min(pt.y + this->height, w->top + w->height) - std::max(pt.y, w->top);
				if (x > 0 && y > 0) sum += x * y;
			}
			return sum;
		};
		int64_t best = covered(this->GetCorner(this->corner));
		for (uint i = 0; i < 4 && best > 0; i++) {
			if (int64_t other = covered(this->GetCorner(i)); other < best) {
				best = other;
				this->corner = i;
			}
		}
		Point pt = this->GetCorner(this->corner);
		if (pt.x == this->left && pt.y == this->top) return;
		this->SetDirty();
		this->left = pt.x;
		this->top = pt.y;
		this->SetDirty();
	}

	void OnPaint() override
	{
		Rect r{0, 0, this->width - 1, this->height - 1};
		ClearTouchBackground(r);
		DrawTouchPanel(r, TouchDp(18), TouchTheme::INK);

		int space = TouchDp(12), line = GetCharacterHeight(FontSize::Normal);
		Rect in = r.Shrink(space, space);
		DrawString(in.left, in.right - TouchDp(32), in.top, GetString(STR_FIRST_GAME_TITLE, to_underlying(this->step) + 1, to_underlying(FirstGameStep::End) + 1), TextColour::Yellow);
		int size = TouchDp(20);
		DrawTouchIcon({in.right - size + 1, in.top, in.right, in.top + size - 1}, TouchIcon::Cancel, TouchTheme::GREY);
		this->cross = Rect{r.right - static_cast<int>(TouchDp(48)), 0, r.right, static_cast<int>(TouchDp(44))};
		DrawStringMultiLine(in.left, in.right, in.top + line + TouchDp(6), r.bottom, this->text, TextColour::White);

		bool last = this->step == FirstGameStep::End;
		std::string label = GetString(last ? STR_FIRST_GAME_DONE : STR_FIRST_GAME_SKIP);
		int width = std::max<int>(TouchDp(90), GetStringBoundingBox(label).width + TouchDp(28));
		this->button = {in.right - width + 1, r.bottom - static_cast<int>(TouchDp(8 + BUTTON_DP)), in.right, r.bottom - static_cast<int>(TouchDp(8))};
		DrawTouchPanel(this->button, TouchDp(12), last ? TouchTheme::ACCENT : TouchTheme::BUTTON);
		DrawString(this->button.left, this->button.right, CentreBounds(this->button.top, this->button.bottom, line), label, TextColour::White, AlignmentH::Centre);
	}

	void OnClick(Point pt, WidgetID, int) override
	{
		auto inside = [&](const Rect &r) { return IsInsideMM(pt.x, r.left, r.right + 1) && IsInsideMM(pt.y, r.top, r.bottom + 1); };
		if (inside(this->cross)) {
			SndClickBeep();
			_settings_client.gui.first_game_step = to_underlying(FirstGameStep::Done);
			this->Close();
			return;
		}
		if (!inside(this->button)) return;
		SndClickBeep();
		this->lines_before = CountLines();
		/* Without a line there is nothing to wait for. */
		this->step = this->step == FirstGameStep::Build ? FirstGameStep::Second : static_cast<FirstGameStep>(to_underlying(this->step) + 1);
		_settings_client.gui.first_game_step = to_underlying(this->step);
		if (this->step == FirstGameStep::Done) {
			this->Close();
			return;
		}
		this->text.clear();
		this->Update();
	}
};

static constexpr std::initializer_list<NWidgetPart> _nested_first_game_widgets = {
	NWidget(WWT_PANEL, Colours::Grey, WID_FG_PANEL), EndContainer(),
};

/** Window definition for the card. */
static WindowDesc _first_game_desc(
	WindowPosition::Manual, {}, 0, 0,
	WindowClass::TouchBar, WindowClass::None,
	{WindowDefaultFlag::NoFocus, WindowDefaultFlag::NoClose},
	_nested_first_game_widgets
);

/** Put the card where it belongs after the phone was turned. */
void PositionFirstGameCard(Window *w)
{
	static_cast<FirstGameWindow *>(w)->Position();
}

/** Show the card when it is needed, and let it follow what the player does. */
static const IntervalTimer<TimerWindow> _first_game_timer = {std::chrono::milliseconds(200), [](auto) {
	FirstGameWindow *w = dynamic_cast<FirstGameWindow *>(FindWindowById(WindowClass::TouchBar, FIRST_GAME_WINDOW));
	if (!IsFirstGame() || FindWindowById(WindowClass::TouchBar, 0) == nullptr) {
		if (w != nullptr) w->Close();
		return;
	}
	if (w == nullptr) {
		if (_first_game_starting) {
			Command<Commands::Pause>::Post(PauseMode::Normal, false);
			if (TileIndex mine = GetIndustryPin(FIRST_GAME_MINE); mine != INVALID_TILE) ScrollMainWindowToTile(mine, true);
		}
		_first_game_starting = false;
		new FirstGameWindow(_first_game_desc);
		return;
	}
	w->Update();
	w->Move();

	static uint count = 0;
	bool bright = ++count % 4 < 2;
	if (bright == _first_game_bright) return;
	_first_game_bright = bright;
	FirstGameWindow::ShowHint(_first_game_hint);
}};
