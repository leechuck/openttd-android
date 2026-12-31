/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

/** @file touch_dock.cpp The menus for phones: a dock with buttons, and the sheets they open. */

#include "stdafx.h"
#include "touch_dock.h"
#include "advisor_gui.h"
#include "company_func.h"
#include "first_game.h"
#include "gfx_func.h"
#include "gui.h"
#include "openttd.h"
#include "sound_func.h"
#include "strings_func.h"
#include "toolbar_gui.h"
#include "touch_draw.h"
#include "touch_func.h"
#include "route_planner_gui.h"
#include "train_planner_gui.h"
#include "train_route_gui.h"
#include "vehicle_gui.h"
#include "view3d.h"
#include "viewport_func.h"
#include "window_func.h"
#include "window_gui.h"

#include "widgets/toolbar_widget.h"
#include "widgets/touch_widget.h"

#include "table/strings.h"

#include "safeguards.h"

static constexpr int DOCK_WINDOW = 0; ///< Window number of the dock.
static constexpr int SHEET_WINDOW = 1; ///< Window number of the sheet.

static constexpr uint MARGIN_DP = 8; ///< Space around panels.
static constexpr uint RADIUS_DP = 18; ///< Radius of the corners of panels.

/** The sheets with tiles. */
enum class SheetPage : uint8_t {
	Build, ///< Most used for building.
	BuildMore, ///< Everything else for building.
	Vehicles, ///< Most used for vehicles and stations.
	VehiclesMore, ///< Everything else for vehicles and stations.
	Menu, ///< Most used of the rest.
	MenuMore, ///< Everything else.
	End,
};

/** Something to touch on a sheet. */
struct SheetItem {
	TouchIcon icon; ///< Its icon.
	StringID text; ///< Its name.
	WidgetID widget; ///< The button of the toolbar it belongs to.
	void (*action)(); ///< What it does, or \c nullptr to open the whole menu of the button.
};

/* Most used first. What is not here directly is in the complete menus on the second sheet, see the test "TouchMenus". */

static const SheetItem _sheet_build[] = {
	{TouchIcon::Map, STR_DOCK_NEW_ROUTE, WID_TN_RAILS, []() { ShowRoutePlanner(); }},
	{TouchIcon::Tracks, STR_DOCK_RAILWAY, WID_TN_RAILS, []() { SelectToolbarMenu(WID_TN_RAILS, _last_built_railtype); }},
	{TouchIcon::Road, STR_DOCK_ROAD, WID_TN_ROADS, []() { SelectToolbarMenu(WID_TN_ROADS, _last_built_roadtype); }},
	{TouchIcon::Plane, STR_DOCK_AIRPORT, WID_TN_AIR, []() { SelectToolbarMenu(WID_TN_AIR, 0); }},
	{TouchIcon::Ship, STR_DOCK_WATER, WID_TN_WATER, []() { SelectToolbarMenu(WID_TN_WATER, 0); }},
	{TouchIcon::Build, STR_DOCK_LAND, WID_TN_LANDSCAPE, []() { SelectToolbarMenu(WID_TN_LANDSCAPE, 0); }},
	{TouchIcon::Tree, STR_DOCK_TREES, WID_TN_LANDSCAPE, []() { SelectToolbarMenu(WID_TN_LANDSCAPE, 1); }},
	{TouchIcon::Factory, STR_DOCK_FUND_INDUSTRY, WID_TN_INDUSTRIES, []() { SelectToolbarMenu(WID_TN_INDUSTRIES, 2); }},
};

static const SheetItem _sheet_build_more[] = {
	{TouchIcon::Tracks, STR_DOCK_RAIL_TYPES, WID_TN_RAILS, nullptr},
	{TouchIcon::Road, STR_DOCK_ROAD_TYPES, WID_TN_ROADS, nullptr},
	{TouchIcon::Tram, STR_DOCK_TRAMS, WID_TN_TRAMS, nullptr},
	{TouchIcon::Sign, STR_DOCK_SIGN, WID_TN_LANDSCAPE, []() { SelectToolbarMenu(WID_TN_LANDSCAPE, 2); }},
	{TouchIcon::Build, STR_DOCK_LAND_OBJECTS, WID_TN_LANDSCAPE, nullptr},
	{TouchIcon::House, STR_DOCK_TOWN_MENU, WID_TN_TOWNS, nullptr},
};

/** Whether the phone is held upright. */
static bool IsUpright()
{
	return _screen.width < _screen.height;
}

/** Show the vehicles of the player. The list with groups is too wide for a phone held upright. */
template <VehicleType Ttype>
static void ShowOwnVehicles()
{
	if (IsUpright()) {
		ShowPlainVehicleListWindow(_local_company, Ttype);
	} else {
		ShowVehicleListWindow(_local_company, Ttype);
	}
}

static const SheetItem _sheet_vehicles[] = {
	{TouchIcon::Build, STR_DOCK_NEW_TRAIN, WID_TN_RAILS, []() { ShowTrainPlanner(); }},
	{TouchIcon::Map, STR_DOCK_NEW_ROUTE, WID_TN_RAILS, []() { ShowRoutePlanner(); }},
	{TouchIcon::Flag, STR_DOCK_ROUTES, WID_TN_TRAINS, []() { ShowRouteList(); }},
	{TouchIcon::Train, STR_DOCK_TRAINS, WID_TN_TRAINS, &ShowOwnVehicles<VehicleType::Train>},
	{TouchIcon::Bus, STR_DOCK_ROAD_VEHICLES, WID_TN_ROADVEHS, &ShowOwnVehicles<VehicleType::Road>},
	{TouchIcon::Ship, STR_DOCK_SHIPS, WID_TN_SHIPS, &ShowOwnVehicles<VehicleType::Ship>},
	{TouchIcon::Plane, STR_DOCK_AIRCRAFT, WID_TN_AIRCRAFT, &ShowOwnVehicles<VehicleType::Aircraft>},
	{TouchIcon::Station, STR_DOCK_STATIONS, WID_TN_STATIONS, []() { SelectToolbarMenu(WID_TN_STATIONS, _local_company.base()); }},
};

static const SheetItem _sheet_vehicles_more[] = {
	{TouchIcon::Train, STR_DOCK_ALL_TRAINS, WID_TN_TRAINS, nullptr},
	{TouchIcon::Bus, STR_DOCK_ALL_ROAD_VEHICLES, WID_TN_ROADVEHS, nullptr},
	{TouchIcon::Ship, STR_DOCK_ALL_SHIPS, WID_TN_SHIPS, nullptr},
	{TouchIcon::Plane, STR_DOCK_ALL_AIRCRAFT, WID_TN_AIRCRAFT, nullptr},
	{TouchIcon::Station, STR_DOCK_ALL_STATIONS, WID_TN_STATIONS, nullptr},
};

static const SheetItem _sheet_menu[] = {
	{TouchIcon::Coins, STR_DOCK_FINANCES, WID_TN_FINANCES, []() { SelectToolbarMenu(WID_TN_FINANCES, _local_company.base()); }},
	{TouchIcon::House, STR_DOCK_TOWNS, WID_TN_TOWNS, []() { SelectToolbarMenu(WID_TN_TOWNS, 0); }},
	{TouchIcon::Factory, STR_DOCK_INDUSTRIES, WID_TN_INDUSTRIES, []() { SelectToolbarMenu(WID_TN_INDUSTRIES, 0); }},
	{TouchIcon::Graph, STR_DOCK_GRAPHS, WID_TN_GRAPHS, nullptr},
	{TouchIcon::Mail, STR_DOCK_MESSAGES, WID_TN_MESSAGES, nullptr},
	{TouchIcon::Save, STR_DOCK_SAVE, WID_TN_SAVE, nullptr},
	{TouchIcon::Settings, STR_DOCK_SETTINGS, WID_TN_SETTINGS, []() { SelectToolbarMenu(WID_TN_SETTINGS, 0); }},
};

static const SheetItem _sheet_menu_more[] = {
	{TouchIcon::Map, STR_DOCK_MAPS, WID_TN_SMALL_MAP, nullptr},
	{TouchIcon::Settings, STR_DOCK_DISPLAY, WID_TN_SETTINGS, nullptr},
	{TouchIcon::Company, STR_DOCK_COMPANIES, WID_TN_COMPANIES, nullptr},
	{TouchIcon::Coins, STR_DOCK_ALL_FINANCES, WID_TN_FINANCES, nullptr},
	{TouchIcon::Factory, STR_DOCK_INDUSTRY_MENU, WID_TN_INDUSTRIES, nullptr},
	{TouchIcon::Percent, STR_DOCK_SUBSIDIES, WID_TN_SUBSIDIES, []() { SelectToolbarMenu(WID_TN_SUBSIDIES, 0); }},
	{TouchIcon::Trophy, STR_DOCK_LEAGUE, WID_TN_LEAGUE, nullptr},
	{TouchIcon::Flag, STR_DOCK_GOALS, WID_TN_GOAL, nullptr},
	{TouchIcon::Book, STR_DOCK_STORY, WID_TN_STORY, nullptr},
	{TouchIcon::Music, STR_DOCK_SOUND, WID_TN_MUSIC_SOUND, []() { SelectToolbarMenu(WID_TN_MUSIC_SOUND, 0); }},
	{TouchIcon::ZoomIn, STR_DOCK_ZOOM_IN, WID_TN_ZOOM_IN, nullptr},
	{TouchIcon::ZoomOut, STR_DOCK_ZOOM_OUT, WID_TN_ZOOM_OUT, nullptr},
	{TouchIcon::Info, STR_DOCK_HELP, WID_TN_HELP, nullptr},
	{TouchIcon::Compass, STR_DOCK_NORTH, WID_TN_SMALL_MAP, []() { View3DTurnNorth(); }},
};

/** Get what is on a sheet. */
static std::span<const SheetItem> GetSheetItems(SheetPage page)
{
	switch (page) {
		case SheetPage::Build: return _sheet_build;
		case SheetPage::BuildMore: return _sheet_build_more;
		case SheetPage::Vehicles: return _sheet_vehicles;
		case SheetPage::VehiclesMore: return _sheet_vehicles_more;
		case SheetPage::Menu: return _sheet_menu;
		case SheetPage::MenuMore: return _sheet_menu_more;
		default: NOT_REACHED();
	}
}

/** Whether this is a second sheet, reached from the one before it. */
static bool IsSecondSheet(SheetPage page)
{
	return to_underlying(page) % 2 == 1;
}

/**
 * Whether a button of the toolbar can be reached from the dock.
 * @param widget The button.
 * @param complete Whether to look for the complete menu of the button only.
 */
bool IsInTouchMenus(WidgetID widget, bool complete)
{
	for (SheetPage page = SheetPage::Build; page != SheetPage::End; page = static_cast<SheetPage>(to_underlying(page) + 1)) {
		for (const SheetItem &item : GetSheetItems(page)) {
			if (item.widget == widget && (!complete || item.action == nullptr)) return true;
		}
	}
	return false;
}

/** Get where the dock is: at the bottom when the phone is held upright, else on the right, both within reach of the thumb. */
static Rect GetDockRect()
{
	int margin = TouchDp(MARGIN_DP);
	int width, height, left;
	if (IsUpright()) {
		width = std::min<int>(_screen.width - 2 * margin, TouchDp(440));
		height = TouchDp(62);
		left = (_screen.width - width) / 2;
	} else {
		width = TouchDp(76);
		height = std::min<int>(_screen.height - 2 * margin, TouchDp(400));
		left = _screen.width - margin - width;
	}
	int bottom = _screen.height - 1 - margin;
	return {left, bottom - height + 1, left + width - 1, bottom};
}

/** Get the lowest row that is free for windows. */
int GetPhoneViewBottom()
{
	return IsUpright() && FindWindowById(WindowClass::TouchBar, DOCK_WINDOW) != nullptr ? GetDockRect().top - TouchDp(MARGIN_DP) : _screen.height;
}

/** Get the largest area for menus: next to the dock. */
Rect GetTouchSheetArea()
{
	Rect dock = GetDockRect();
	int margin = TouchDp(MARGIN_DP);
	if (IsUpright()) return {dock.left, _screen.height / 4, dock.right, dock.top - 1 - margin};
	int right = dock.left - 1 - margin;
	return {std::max<int>(margin, right + 1 - TouchDp(480)), margin, right, _screen.height - 1 - margin};
}

/**
 * Get where to put a window with tools for building: next to the dock, near the thumb.
 * @param width The width of the window.
 * @param height The height of the window.
 */
Point GetPhoneToolsPosition(int width, int height)
{
	Rect area = GetTouchSheetArea();
	return {std::max(0, CentreBounds(area.left, area.right, width)), area.bottom + 1 - height};
}

/** Get the width of the panel with the money and the date. */
int GetPhoneStatusWidth()
{
	int margin = TouchDp(MARGIN_DP);
	return std::min<int>(_screen.width - 3 * margin - 3 * TouchDp(46), TouchDp(300));
}

/**
 * Put the panels at the top of the screen where they belong.
 * @param w The main toolbar or the status bar.
 */
void PositionPhoneBar(Window *w)
{
	int margin = TouchDp(MARGIN_DP);
	w->left = margin;
	w->top = margin;
	if (w->window_class == WindowClass::Statusbar) {
		const Window *toolbar = FindWindowById(WindowClass::MainToolbar, 0);
		if (toolbar != nullptr) w->left += toolbar->width + margin;
	}
}

/**
 * Draw the buttons at the top of the screen.
 * @param r Where they are.
 */
void DrawPhoneToolbar(const Rect &r)
{
	ClearTouchBackground(r);
	DrawTouchPanel(r, TouchDp(14), TouchTheme::PAPER);

	bool paused = _pause_mode.Any(), fast = _game_speed != 100;
	const std::pair<TouchIcon, bool> buttons[] = {{paused ? TouchIcon::Play : TouchIcon::Pause, paused}, {TouchIcon::Fast, fast}, {TouchIcon::Map, false}};
	int width = r.Width() / static_cast<int>(std::size(buttons)), x = r.left;
	int space = TouchDp(4);
	for (const auto &[icon, active] : buttons) {
		Rect button = r.WithX(x, x + width - 1);
		if (icon == TouchIcon::Fast && !active && HasFirstGameHint(FirstGameHint::Faster)) DrawTouchPanel(button.Shrink(space), TouchDp(11), TouchTheme::HINT);
		if (active) DrawTouchPanel(button.Shrink(space), TouchDp(11), TouchTheme::ACCENT);
		DrawTouchIcon(button.Shrink((width - TouchDp(24)) / 2, (r.Height() - TouchDp(24)) / 2), icon, active ? TouchTheme::WHITE : TouchTheme::INK);
		x += width;
	}
}

/** Draw an icon with a text below it. */
static void DrawIconAndText(const Rect &r, TouchIcon icon, const std::string &text, Colour colour, TextColour text_colour, bool two_lines)
{
	int icon_size = TouchDp(26);
	int line = GetCharacterHeight(FontSize::Normal);
	int height = icon_size + TouchDp(3) + line * (two_lines ? 2 : 1);
	int top = CentreBounds(r.top, r.bottom, height);
	DrawTouchIcon({r.left, top, r.right, top + icon_size - 1}, icon, colour);
	top += icon_size + TouchDp(3);
	if (two_lines) {
		DrawStringMultiLine(r.left, r.right, top, top + 2 * line, text, text_colour, {AlignmentH::Centre, AlignmentV::Top});
	} else {
		DrawString(r.left, r.right, top, text, text_colour, AlignmentH::Centre);
	}
}

/** Menu with large tiles. */
struct TouchSheetWindow : Window {
	SheetPage page; ///< What is shown.
	std::chrono::steady_clock::time_point opened = std::chrono::steady_clock::now(); ///< When it was opened.

	TouchSheetWindow(WindowDesc &desc, SheetPage page) : Window(desc), page(page)
	{
		this->InitNested(SHEET_WINDOW);
		this->flags.Reset(WindowFlag::WhiteBorder);
		this->Position();
		SetFocusedWindow(this);
	}

	void OnFocusLost(bool closing) override
	{
		if (!closing) this->Close();
	}

	/** Number of tiles: a second sheet starts with the way back, a first one ends with the way to the second. */
	size_t CountTiles() const { return GetSheetItems(this->page).size() + 1; }
	uint GetColumns() const { return IsUpright() ? 4 : 5; }
	uint GetRows() const { return CeilDiv(static_cast<uint>(this->CountTiles()), this->GetColumns()); }

	void UpdateWidgetSize(WidgetID, Dimension &size, const Dimension &, Dimension &, Dimension &) override
	{
		size.width = GetTouchSheetArea().Width();
		size.height = this->GetRows() * TouchDp(84) + 2 * TouchDp(MARGIN_DP);
	}

	Point OnInitialPosition(int16_t sm_width, int16_t sm_height, int) override
	{
		Rect area = GetTouchSheetArea();
		return {area.right + 1 - sm_width, area.bottom + 1 - sm_height};
	}

	/** Put the sheet next to the dock. */
	void Position()
	{
		Point pt = this->OnInitialPosition(this->width, this->height, 0);
		this->SetDirty();
		this->left = pt.x;
		this->top = pt.y;
		this->SetDirty();
	}

	/** Get the place of a tile within the window. */
	Rect GetTile(size_t index) const
	{
		int margin = TouchDp(MARGIN_DP);
		int columns = this->GetColumns();
		int width = (this->width - 2 * margin) / columns, height = (this->height - 2 * margin) / static_cast<int>(this->GetRows());
		int column = static_cast<int>(index) % columns, row = static_cast<int>(index) / columns;
		if (_current_text_dir == TD_RTL) column = columns - 1 - column;
		int left = margin + column * width, top = margin + row * height;
		return {left, top, left + width - 1, top + height - 1};
	}

	/** Get what is on a tile, or \c nullptr for the way to the other sheet. */
	const SheetItem *GetItem(size_t index) const
	{
		std::span<const SheetItem> items = GetSheetItems(this->page);
		if (IsSecondSheet(this->page)) return index == 0 ? nullptr : &items[index - 1];
		return index == items.size() ? nullptr : &items[index];
	}

	/** Whether something can't be used now. */
	static bool IsUnavailable(const SheetItem *item)
	{
		if (item == nullptr) return false;
		const Window *toolbar = FindWindowById(WindowClass::MainToolbar, 0);
		return toolbar == nullptr || toolbar->IsWidgetDisabled(item->widget);
	}

	void OnPaint() override
	{
		Rect r{0, 0, this->width - 1, this->height - 1};
		ClearTouchBackground(r);
		DrawTouchPanel(r, TouchDp(RADIUS_DP), TouchTheme::PAPER);
		for (size_t i = 0; i < this->CountTiles(); i++) {
			Rect tile = this->GetTile(i).Shrink(TouchDp(3));
			const SheetItem *item = this->GetItem(i);
			bool grey = IsUnavailable(item);
			bool hint = item != nullptr && item->text == STR_DOCK_NEW_ROUTE && HasFirstGameHint(FirstGameHint::NewRoute);
			DrawTouchPanel(tile, TouchDp(13), hint ? TouchTheme::HINT : TouchTheme::TILE);
			TouchIcon icon = item != nullptr ? item->icon : IsSecondSheet(this->page) ? TouchIcon::Back : TouchIcon::More;
			StringID text = item != nullptr ? item->text : IsSecondSheet(this->page) ? STR_DOCK_BACK : STR_DOCK_MORE;
			DrawIconAndText(tile.Shrink(TouchDp(2), 0), icon, GetString(text), grey ? TouchTheme::GREY : item == nullptr ? TouchTheme::ACCENT : TouchTheme::INK, grey ? TextColour::Grey : TextColour::Black, true);
		}
	}

	void OnClick(Point pt, WidgetID, int) override
	{
		for (size_t i = 0; i < this->CountTiles(); i++) {
			Rect tile = this->GetTile(i);
			if (!IsInsideMM(pt.x, tile.left, tile.right + 1) || !IsInsideMM(pt.y, tile.top, tile.bottom + 1)) continue;

			const SheetItem *item = this->GetItem(i);
			if (IsUnavailable(item)) return;
			SndClickBeep();
			if (item == nullptr) {
				this->page = static_cast<SheetPage>(to_underlying(this->page) ^ 1);
				this->SetDirty();
				this->ReInit();
				this->Position();
				return;
			}
			SheetItem chosen = *item;
			this->Close();
			if (chosen.action != nullptr) {
				chosen.action();
			} else {
				ClickToolbarButton(chosen.widget);
			}
			return;
		}
	}
};

static constexpr std::initializer_list<NWidgetPart> _nested_touch_sheet_widgets = {
	NWidget(WWT_PANEL, Colours::Grey, WID_TS_PANEL), EndContainer(),
};

/** Window definition for the sheets. */
static WindowDesc _touch_sheet_desc(
	WindowPosition::Manual, {}, 0, 0,
	WindowClass::TouchBar, WindowClass::None,
	{WindowDefaultFlag::NoClose},
	_nested_touch_sheet_widgets
);

/** Get the open sheet, or \c nullptr. */
static TouchSheetWindow *GetSheet()
{
	return dynamic_cast<TouchSheetWindow *>(FindWindowById(WindowClass::TouchBar, SHEET_WINDOW));
}

/** Whether a sheet is open. */
bool IsTouchSheetOpen()
{
	return GetSheet() != nullptr;
}

/** Whether something is on the open sheet. */
bool HasTouchSheetItem(StringID text)
{
	const TouchSheetWindow *sheet = GetSheet();
	return sheet != nullptr && std::ranges::any_of(GetSheetItems(sheet->page), [text](const SheetItem &item) { return item.text == text; });
}

/**
 * Close the sheet; from a second one, go back to the first.
 * @return Whether there was one.
 */
bool CloseTouchSheet()
{
	TouchSheetWindow *sheet = GetSheet();
	if (sheet == nullptr) return false;
	sheet->Close();
	return true;
}

/** Dock with the menus. While a tool is used it has what changes that tool instead. */
struct TouchDockWindow : Window {
	/** What the dock looks like. */
	struct State {
		bool tool = false; ///< Whether a tool is selected.
		bool ctrl = false; ///< Whether Ctrl is switched on.
		bool estimate = false; ///< Whether estimating costs is switched on.
		bool held = false; ///< Whether something was drawn that is to be confirmed.
		std::optional<Money> price{}; ///< What that costs.
		bool tracks = false; ///< Whether the tracks are highlighted.
		std::optional<SheetPage> page{}; ///< The open sheet.

		bool operator==(const State &) const = default;
	};
	State state{}; ///< What was drawn last.

	/** A button of the dock. */
	struct Button {
		TouchIcon icon; ///< Its icon.
		StringID text; ///< Its name.
		bool active; ///< Whether it is switched on.
		void (*action)(); ///< What it does, or \c nullptr if it only tells something.
		std::string label{}; ///< Text to show instead of its name.
	};

	TouchDockWindow(WindowDesc &desc) : Window(desc)
	{
		this->InitNested(DOCK_WINDOW);
		this->flags.Reset(WindowFlag::WhiteBorder);
		PositionTouchBar(this);
	}

	void Close([[maybe_unused]] int data = 0) override
	{
		_touch.ctrl = _touch.estimate = false;
		CloseTouchSheet();
		this->Window::Close();
	}

	/** Open a sheet, or close it if it is the open one. */
	template <SheetPage Tpage>
	static void ToggleSheet()
	{
		TouchSheetWindow *sheet = GetSheet();
		bool close = sheet != nullptr && to_underlying(sheet->page) / 2 == to_underlying(Tpage) / 2;
		CloseTouchSheet();
		if (!close) new TouchSheetWindow(_touch_sheet_desc, Tpage);
	}

	/** Get the buttons there are now. */
	std::vector<Button> GetButtons() const
	{
		if (this->state.held) {
			std::string price = this->state.price.has_value() ? GetString(STR_JUST_CURRENCY_SHORT, *this->state.price) : GetString(STR_DOCK_NO_PRICE);
			return {
				{TouchIcon::Cancel, STR_DOCK_CANCEL, false, []() { VpCancelPlaceSizing(); }},
				{TouchIcon::Coins, STR_NULL, false, nullptr, price},
				{TouchIcon::Check, STR_DOCK_BUILD, false, []() { VpConfirmPlaceSizing(); }},
			};
		}
		if (this->state.tool || _game_mode != GameMode::Normal) {
			return {
				{TouchIcon::Ctrl, STR_TOUCH_BAR_CTRL, this->state.ctrl, []() { _touch.ctrl = !_touch.ctrl; }},
				{TouchIcon::Coins, STR_TOUCH_BAR_ESTIMATE, this->state.estimate, []() { _touch.estimate = !_touch.estimate; }},
				{TouchIcon::Tracks, STR_TOUCH_BAR_TRACKS, this->state.tracks, []() { _view3d.highlight = !_view3d.highlight; }},
				{TouchIcon::Check, STR_TOUCH_BAR_STOP, false, []() { HandleBackButton(); }},
			};
		}
		auto is_open = [this](SheetPage page) { return this->state.page.has_value() && to_underlying(*this->state.page) / 2 == to_underlying(page) / 2; };
		return {
			{TouchIcon::Build, STR_DOCK_BUILD, is_open(SheetPage::Build), &ToggleSheet<SheetPage::Build>},
			{TouchIcon::Train, STR_DOCK_VEHICLES, is_open(SheetPage::Vehicles), &ToggleSheet<SheetPage::Vehicles>},
			{TouchIcon::Tracks, STR_TOUCH_BAR_TRACKS, this->state.tracks, []() { _view3d.highlight = !_view3d.highlight; }},
			{TouchIcon::Tips, STR_TOUCH_BAR_TIPS, false, []() { ShowAdvisor(); }},
			{TouchIcon::More, STR_DOCK_MENU, is_open(SheetPage::Menu), &ToggleSheet<SheetPage::Menu>},
		};
	}

	/** Get the place of a button within the window. */
	Rect GetButton(size_t index, size_t count) const
	{
		int space = TouchDp(4), i = static_cast<int>(index), n = static_cast<int>(count);
		if (IsUpright()) {
			if (_current_text_dir == TD_RTL) i = n - 1 - i;
			int size = this->width - 2 * space;
			return {space + size * i / n, space, space + size * (i + 1) / n - 1, this->height - 1 - space};
		}
		int size = this->height - 2 * space;
		return {space, space + size * i / n, this->width - 1 - space, space + size * (i + 1) / n - 1};
	}

	void UpdateWidgetSize(WidgetID, Dimension &size, const Dimension &, Dimension &, Dimension &) override
	{
		Rect r = GetDockRect();
		size = {static_cast<uint>(r.Width()), static_cast<uint>(r.Height())};
	}

	Point OnInitialPosition(int16_t, int16_t, int) override
	{
		Rect r = GetDockRect();
		return {r.left, r.top};
	}

	void OnPaint() override
	{
		Rect r{0, 0, this->width - 1, this->height - 1};
		ClearTouchBackground(r);
		DrawTouchPanel(r, TouchDp(RADIUS_DP), TouchTheme::PAPER);
		std::vector<Button> buttons = this->GetButtons();
		for (size_t i = 0; i < buttons.size(); i++) {
			const Button &button = buttons[i];
			Rect place = this->GetButton(i, buttons.size()).Shrink(TouchDp(1));
			bool stop = button.icon == TouchIcon::Check;
			if (button.active || stop) DrawTouchPanel(place, TouchDp(14), stop && !this->state.held ? TouchTheme::WARN : TouchTheme::ACCENT);
			bool hint = (button.action == &ToggleSheet<SheetPage::Build> && HasFirstGameHint(FirstGameHint::BuildMenu)) || (button.icon == TouchIcon::Tips && HasFirstGameHint(FirstGameHint::Tips));
			if (hint && !button.active) DrawTouchPanel(place, TouchDp(14), TouchTheme::HINT);
			bool bright = button.active || stop;
			DrawIconAndText(place, button.icon, button.label.empty() ? GetString(button.text) : button.label, bright ? TouchTheme::WHITE : TouchTheme::INK, bright ? TextColour::White : TextColour::Black, false);
		}
	}

	void OnClick(Point pt, WidgetID, int) override
	{
		std::vector<Button> buttons = this->GetButtons();
		for (size_t i = 0; i < buttons.size(); i++) {
			Rect place = this->GetButton(i, buttons.size());
			if (!IsInsideMM(pt.x, place.left, place.right + 1) || !IsInsideMM(pt.y, place.top, place.bottom + 1)) continue;
			if (buttons[i].action == nullptr) return;
			SndClickBeep();
			buttons[i].action();
			this->Update();
			return;
		}
	}

	/** Make the buttons show the current state. */
	void Update()
	{
		bool tool = HasTouchTool();
		if (this->state.tool && !tool) {
			/* The modifiers were meant for that tool; do not let them surprise the player later. */
			_touch.ctrl = _touch.estimate = false;
		}
		bool held = IsPlaceSizingHeld();
		State now{tool, _touch.ctrl, _touch.estimate, held, held ? _touch.price : std::nullopt, _view3d.highlight, {}};
		if (const TouchSheetWindow *sheet = GetSheet(); sheet != nullptr) now.page = sheet->page;
		if (now == this->state) return;
		this->state = now;
		this->SetDirty();
	}

	void OnRealtimeTick([[maybe_unused]] uint delta_ms) override
	{
		this->Update();
	}
};

static constexpr std::initializer_list<NWidgetPart> _nested_touch_dock_widgets = {
	NWidget(WWT_PANEL, Colours::Grey, WID_TD_PANEL), EndContainer(),
};

/** Window definition for the dock. */
static WindowDesc _touch_dock_desc(
	WindowPosition::Manual, {}, 0, 0,
	WindowClass::TouchBar, WindowClass::None,
	{WindowDefaultFlag::NoFocus, WindowDefaultFlag::NoClose},
	_nested_touch_dock_widgets
);

/** Show the dock, if the interface is adjusted to fingers. */
void ShowTouchBar()
{
	if (_touch.ui && FindWindowById(WindowClass::TouchBar, DOCK_WINDOW) == nullptr) new TouchDockWindow(_touch_dock_desc);
}

/**
 * Put the dock or a sheet where it belongs, in the size for how the phone is held now.
 * @param w The window.
 * @return X coordinate of its left edge.
 */
int PositionTouchBar(Window *w)
{
	w->SetDirty();
	if (w->window_number == FIRST_GAME_WINDOW) {
		PositionFirstGameCard(w);
		return w->left;
	}
	if (w->window_number == SHEET_WINDOW) {
		w->ReInit();
		static_cast<TouchSheetWindow *>(w)->Position();
		return w->left;
	}
	Rect r = GetDockRect();
	if (w->width != r.Width() || w->height != r.Height()) w->ReInit();
	w->left = r.left;
	w->top = r.top;
	w->SetDirty();
	return w->left;
}
