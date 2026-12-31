/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

/** @file station_picker_gui.cpp Window to choose the stations at the ends of a new line. */

#include "stdafx.h"
#include "company_func.h"
#include "core/backup_type.hpp"
#include "core/geometry_func.hpp"
#include "gfx_func.h"
#include "palette_func.h"
#include "rail_design_gui.h"
#include "sound_func.h"
#include "station_picker_gui.h"
#include "strings_func.h"
#include "touch_func.h"
#include "window_func.h"
#include "window_gui.h"
#include "zoom_func.h"

#include "widgets/station_picker_widget.h"

#include "table/strings.h"

#include "safeguards.h"

/** What can be chosen, in this order. */
static constexpr RailDesignType STATIONS[] = {
	RailDesignType::End, // Automatic.
	RailDesignType::Terminus,
	RailDesignType::TerminusBridge,
	RailDesignType::LargeTerminus,
	RailDesignType::CompactTerminus,
	RailDesignType::GiantTerminus,
	RailDesignType::RoRo,
	RailDesignType::RoRoLoop,
	RailDesignType::RoRoLongExit,
	RailDesignType::RoRoBay,
	RailDesignType::RoRoWaiting,
};

/** Whether there is more room beside each other than below each other. */
static bool IsSideways()
{
	return _screen.width > _screen.height;
}

/** Window to choose the stations at the ends of a new line. */
struct StationPickerWindow : Window {
	static constexpr int NUMBER = 2; ///< Number of this window.
	static constexpr uint8_t PICTURE_TRACKS = 2; ///< Number of platforms in the pictures.
	static constexpr uint8_t PICTURE_LENGTH = 3; ///< Their length.

	/** What is known about the room for a station. */
	struct Room {
		bool known = false; ///< Whether it was looked for already.
		std::optional<PlannedStop> place; ///< The best place.
	};

	RoutePlanner planner; ///< Knows about the places.
	RouteOptions &options; ///< What the player has chosen.
	std::function<void()> on_change; ///< To be called when that is different.
	size_t end = 0; ///< Which end of the line is shown.
	std::array<Room, std::size(STATIONS)> rooms{}; ///< For each station.
	int columns; ///< Number of pictures beside each other.

	StationPickerWindow(WindowDesc &desc, Window *parent, TileIndex from, TileIndex to, RouteWeights weights, RouteOptions &options, std::function<void()> &&on_change) :
			Window(desc), options(options), on_change(std::move(on_change)), columns(IsSideways() ? 6 : 3)
	{
		this->parent = parent;
		this->planner.Start(from, to, weights);
		this->InitNested(NUMBER);
		this->SetDirty();
		int right = _screen.width;
		if (const Window *dock = FindWindowById(WindowClass::TouchBar, 0); dock != nullptr && IsSideways()) right = dock->left;
		this->left = std::max(0, (right - this->width) / 2);
		this->top = std::max(GetMainViewTop(), std::min(this->top, GetMainViewBottom() - this->height));
		this->Update();
	}

	/** Get the station that is chosen for this end. */
	RouteEndStation &GetEnd() { return this->options.ends[this->end]; }
	/** @copydoc GetEnd */
	const RouteEndStation &GetEnd() const { return this->options.ends[this->end]; }

	/** Get which of #STATIONS is chosen. */
	size_t GetSelected() const
	{
		return std::ranges::find(STATIONS, this->GetEnd().type) - std::begin(STATIONS);
	}

	/** Get the layout for the number of platforms the player wants. */
	static RailDesignSpec GetSpec(const RouteEndStation &station)
	{
		RailDesignSpec spec{station.type == RailDesignType::End ? RailDesignType::Terminus : station.type};
		spec.tracks = station.platforms;
		return spec;
	}

	/** Get the next number of platforms, or \c std::nullopt when there is none. Before the first one is "as many as needed". */
	std::optional<uint8_t> GetNextTracks(int change) const
	{
		RailDesignSpec spec = GetSpec(this->GetEnd());
		if (!spec.HasTracks()) return std::nullopt;
		if (spec.tracks == 0) {
			if (change < 0) return std::nullopt;
			spec.tracks = PICTURE_TRACKS;
			return spec.GetTracks();
		}
		if (change < 0 && spec.GetTracks() <= RailDesignSpec{spec.type, PICTURE_TRACKS}.GetTracks()) return 0;
		return spec.ChangeTracks(change) ? std::optional<uint8_t>(spec.tracks) : std::nullopt;
	}

	/** Get the next length of the platforms. */
	std::optional<uint8_t> GetNextLength(int change) const
	{
		uint8_t length = this->options.length;
		if (length == 0) return change > 0 ? std::optional<uint8_t>(RoutePlanner::MIN_LENGTH) : std::nullopt;
		if (change < 0) return length <= RoutePlanner::MIN_LENGTH ? 0 : length - 1;
		return length < MAX_LENGTH ? std::optional<uint8_t>(length + 1) : std::nullopt;
	}
	static constexpr uint8_t MAX_LENGTH = 12; ///< The longest platforms that can be chosen.

	/** Make the buttons show what is possible, and look for room again. */
	void Update()
	{
		this->rooms = {};
		this->SetWidgetLoweredState(WID_SP_FROM, this->end == 0);
		this->SetWidgetLoweredState(WID_SP_TO, this->end == 1);
		this->SetWidgetDisabledState(WID_SP_TRACKS_LESS, !this->GetNextTracks(-1).has_value());
		this->SetWidgetDisabledState(WID_SP_TRACKS_MORE, !this->GetNextTracks(1).has_value());
		this->SetWidgetDisabledState(WID_SP_LENGTH_LESS, !this->GetNextLength(-1).has_value());
		this->SetWidgetDisabledState(WID_SP_LENGTH_MORE, !this->GetNextLength(1).has_value());
		this->SetDirty();
	}

	/** The player has chosen something else. */
	void Changed()
	{
		this->Update();
		this->on_change();
	}

	/** Look for room for one of the stations at a time, as that takes a moment. The chosen one comes first. */
	void OnRealtimeTick([[maybe_unused]] uint delta_ms) override
	{
		size_t next = this->GetSelected();
		if (this->rooms[next].known) next = std::ranges::find(this->rooms, false, &Room::known) - this->rooms.begin();
		if (next == this->rooms.size()) return;
		RouteEndStation station{STATIONS[next], STATIONS[next] == this->GetEnd().type ? this->GetEnd().platforms : uint8_t{0}};
		this->rooms[next] = {true, this->planner.FindRoom(this->end, station, this->options.length)};
		this->SetWidgetDirty(WID_SP_LIST);
		this->SetWidgetDirty(WID_SP_ROOM);
	}

	std::string GetWidgetString(WidgetID widget, StringID stringid) const override
	{
		switch (widget) {
			case WID_SP_TRACKS: {
				RailDesignSpec spec = GetSpec(this->GetEnd());
				if (spec.tracks == 0 && spec.HasTracks()) return GetString(STR_STATION_PICKER_TRACKS_AUTOMATIC);
				return GetString(STR_STATION_PICKER_TRACKS, spec.GetTracks());
			}

			case WID_SP_LENGTH: return this->options.length == 0 ? GetString(STR_STATION_PICKER_LENGTH_AUTOMATIC) : GetString(STR_STATION_PICKER_LENGTH, this->options.length);

			case WID_SP_ROOM: {
				if (!this->GetEnd().IsChosen()) return {}; // It depends on the line.
				const Room &room = this->rooms[this->GetSelected()];
				if (!room.known) return GetString(STR_STATION_PICKER_LOOKING);
				if (!room.place.has_value()) return GetString(STR_STATION_PICKER_NO_ROOM);
				const RailDesign design = GetRailDesign(room.place->design);
				return GetString(STR_STATION_PICKER_ROOM, std::max(design.width, design.height), std::min(design.width, design.height), room.place->cost);
			}

			default: return this->Window::GetWidgetString(widget, stringid);
		}
	}

	/** Get the name of a station. */
	static StringID GetName(RailDesignType type)
	{
		return type == RailDesignType::End ? STR_STATION_PICKER_AUTOMATIC : STR_RAIL_DESIGN_NAME_TERMINUS + to_underlying(type);
	}

	/** Get what a station is good for. */
	static StringID GetText(RailDesignType type)
	{
		if (type == RailDesignType::RoRo) return STR_STATION_PICKER_RORO_TEXT; // The way back is built as well.
		return type == RailDesignType::End ? STR_STATION_PICKER_AUTOMATIC_TEXT : STR_RAIL_DESIGN_TEXT_TERMINUS + to_underlying(type);
	}

	/** Get the width of a picture, so that all of them fit beside the large buttons. */
	uint GetPictureWidth() const
	{
		int width = _screen.width;
		if (const Window *dock = FindWindowById(WindowClass::TouchBar, 0); dock != nullptr && IsSideways()) width = dock->left;
		return std::min<uint>(TouchDp(150), std::max<int>(width - TouchDp(24), 0) / this->columns);
	}

	/** Get the number of pictures below each other. */
	int GetRows() const { return CeilDiv(static_cast<uint>(std::size(STATIONS)), this->columns); }

	void UpdateWidgetSize(WidgetID widget, Dimension &size, const Dimension &padding, [[maybe_unused]] Dimension &fill, [[maybe_unused]] Dimension &resize) override
	{
		switch (widget) {
			case WID_SP_LIST: {
				/* All of it has to fit on a phone, held either way. */
				uint width = this->GetPictureWidth();
				uint height = std::min<uint>(width * 2 / 3, (_screen.height * 2 / 5) / this->GetRows());
				size.width = std::max(size.width, width * this->columns);
				size.height = std::max(size.height, height * this->GetRows());
				break;
			}

			case WID_SP_TEXT: {
				uint height = 0;
				uint width = this->GetPictureWidth() * this->columns;
				for (RailDesignType type : STATIONS) height = std::max<uint>(height, GetStringHeight(GetText(type), width - padding.width));
				size.height = std::max(size.height, height + padding.height);
				break;
			}

			case WID_SP_TRACKS:
				size.width = std::max({size.width, GetStringBoundingBox(GetString(STR_STATION_PICKER_TRACKS_AUTOMATIC)).width, GetStringBoundingBox(GetString(STR_STATION_PICKER_TRACKS, 8)).width});
				break;

			case WID_SP_LENGTH:
				size.width = std::max({size.width, GetStringBoundingBox(GetString(STR_STATION_PICKER_LENGTH_AUTOMATIC)).width, GetStringBoundingBox(GetString(STR_STATION_PICKER_LENGTH, 12)).width});
				break;

			case WID_SP_FROM: case WID_SP_TO:
				size.height = std::max(size.height, TouchDp(36));
				break;

			case WID_SP_TRACKS_LESS: case WID_SP_TRACKS_MORE: case WID_SP_LENGTH_LESS: case WID_SP_LENGTH_MORE:
				size = maxdim(size, {TouchDp(44), TouchDp(36)});
				break;

			case WID_SP_DONE:
				size.height = std::max(size.height, TouchDp(40));
				break;
		}
	}

	/** Get the place of a picture. */
	Rect GetCell(const Rect &r, size_t index) const
	{
		int width = r.Width() / this->columns, height = r.Height() / this->GetRows();
		int left = r.left + static_cast<int>(index % this->columns) * width, top = r.top + static_cast<int>(index / this->columns) * height;
		return Rect{left, top, left + width - 1, top + height - 1};
	}

	void DrawWidget(const Rect &r, WidgetID widget) const override
	{
		if (widget == WID_SP_TEXT) {
			DrawStringMultiLine(r, GetText(this->GetEnd().type));
			return;
		}
		if (widget != WID_SP_LIST) return;

		for (size_t i = 0; i < std::size(STATIONS); i++) {
			const bool selected = i == this->GetSelected();
			Rect cell = this->GetCell(r, i).Shrink(ScaleGUITrad(1));
			DrawFrameRect(cell, Colours::Grey, selected ? FrameFlag::Lowered : FrameFlags{});
			Rect inner = cell.Shrink(WidgetDimensions::scaled.bevel).Shrink(ScaleGUITrad(1));
			const int text_height = GetCharacterHeight(FontSize::Small);

			Rect picture = inner.Shrink(0, 0, 0, text_height);
			if (STATIONS[i] != RailDesignType::End && picture.Height() > 0) {
				RailDesignSpec spec{STATIONS[i], PICTURE_TRACKS, PICTURE_LENGTH};
				if (selected && this->GetEnd().platforms > 0) spec.tracks = this->GetEnd().platforms;
				DrawPixelInfo tmp_dpi;
				if (FillDrawPixelInfo(&tmp_dpi, picture)) {
					AutoRestoreBackup dpi_backup(_cur_dpi, &tmp_dpi);
					DrawRailDesign(picture.Translate(-picture.left, -picture.top), GetRailDesign(spec));
				}
			}
			bool no_room = this->rooms[i].known && !this->rooms[i].place.has_value();
			if (no_room) GfxFillRect(picture, PC_BLACK, FillRectMode::Checker);
			DrawString(inner.left, inner.right, inner.bottom - text_height + 1, GetString(GetName(STATIONS[i])), no_room ? TextColour::Grey : selected ? TextColour::White : TextColour::Black, AlignmentH::Centre, false, FontSize::Small);
		}
	}

	void OnClick([[maybe_unused]] Point pt, WidgetID widget, [[maybe_unused]] int click_count) override
	{
		switch (widget) {
			case WID_SP_FROM: case WID_SP_TO:
				this->end = widget == WID_SP_TO ? 1 : 0;
				SndClickBeep();
				this->Update();
				break;

			case WID_SP_LIST: {
				const Rect r = this->GetWidget<NWidgetBase>(widget)->GetCurrentRect();
				for (size_t i = 0; i < std::size(STATIONS); i++) {
					if (!IsInsideMM(pt.x, this->GetCell(r, i).left, this->GetCell(r, i).right + 1) || !IsInsideMM(pt.y, this->GetCell(r, i).top, this->GetCell(r, i).bottom + 1)) continue;
					if (i == this->GetSelected()) break;
					this->GetEnd() = {STATIONS[i], 0};
					SndClickBeep();
					this->Changed();
					break;
				}
				break;
			}

			case WID_SP_TRACKS_LESS: case WID_SP_TRACKS_MORE:
				if (auto next = this->GetNextTracks(widget == WID_SP_TRACKS_MORE ? 1 : -1); next.has_value()) {
					this->GetEnd().platforms = *next;
					SndClickBeep();
					this->Changed();
				}
				break;

			case WID_SP_LENGTH_LESS: case WID_SP_LENGTH_MORE:
				if (auto next = this->GetNextLength(widget == WID_SP_LENGTH_MORE ? 1 : -1); next.has_value()) {
					this->options.length = *next;
					SndClickBeep();
					this->Changed();
				}
				break;

			case WID_SP_DONE:
				SndClickBeep();
				this->Close();
				break;
		}
	}
};

/** Make the widgets to change the number and length of the platforms. */
static constexpr std::initializer_list<NWidgetPart> _nested_station_picker_tracks = {
	NWidget(NWID_HORIZONTAL), SetPIP(0, WidgetDimensions::unscaled.hsep_normal, 0),
		NWidget(WWT_TEXT, Colours::Invalid, WID_SP_TRACKS), SetFill(1, 1),
		NWidget(WWT_PUSHTXTBTN, Colours::Grey, WID_SP_TRACKS_LESS), SetStringTip(STR_RAIL_DESIGN_LESS, STR_RAIL_DESIGN_TRACKS_TOOLTIP),
		NWidget(WWT_PUSHTXTBTN, Colours::Grey, WID_SP_TRACKS_MORE), SetStringTip(STR_RAIL_DESIGN_MORE, STR_RAIL_DESIGN_TRACKS_TOOLTIP),
	EndContainer(),
};

/** @copydoc _nested_station_picker_tracks */
static constexpr std::initializer_list<NWidgetPart> _nested_station_picker_length = {
	NWidget(NWID_HORIZONTAL), SetPIP(0, WidgetDimensions::unscaled.hsep_normal, 0),
		NWidget(WWT_TEXT, Colours::Invalid, WID_SP_LENGTH), SetFill(1, 1),
		NWidget(WWT_PUSHTXTBTN, Colours::Grey, WID_SP_LENGTH_LESS), SetStringTip(STR_RAIL_DESIGN_LESS, STR_STATION_PICKER_LENGTH_TOOLTIP),
		NWidget(WWT_PUSHTXTBTN, Colours::Grey, WID_SP_LENGTH_MORE), SetStringTip(STR_RAIL_DESIGN_MORE, STR_STATION_PICKER_LENGTH_TOOLTIP),
	EndContainer(),
};

/** Put the buttons below or beside each other, so all of them fit on the screen. */
static std::unique_ptr<NWidgetBase> MakeStationPickerButtons()
{
	std::unique_ptr<NWidgetPIPContainer> buttons;
	if (IsSideways()) {
		buttons = std::make_unique<NWidgetHorizontal>();
		buttons->SetPIP(0, WidgetDimensions::unscaled.hsep_wide, 0);
	} else {
		buttons = std::make_unique<NWidgetVertical>();
		buttons->SetPIP(0, WidgetDimensions::unscaled.vsep_normal, 0);
	}
	buttons->Add(MakeNWidgets(_nested_station_picker_tracks, nullptr));
	buttons->Add(MakeNWidgets(_nested_station_picker_length, nullptr));
	static constexpr std::initializer_list<NWidgetPart> done = {
		NWidget(WWT_PUSHTXTBTN, Colours::Grey, WID_SP_DONE), SetFill(1, 0), SetStringTip(STR_STATION_PICKER_DONE),
	};
	buttons->Add(MakeNWidgets(done, nullptr));
	return buttons;
}

/** Nested widgets of the window to choose stations. */
static constexpr std::initializer_list<NWidgetPart> _nested_station_picker_widgets = {
	NWidget(NWID_HORIZONTAL),
		NWidget(WWT_CLOSEBOX, Colours::Grey),
		NWidget(WWT_CAPTION, Colours::Grey), SetStringTip(STR_STATION_PICKER_CAPTION, STR_TOOLTIP_WINDOW_TITLE_DRAG_THIS),
	EndContainer(),
	NWidget(NWID_HORIZONTAL, NWidContainerFlag::EqualSize),
		NWidget(WWT_TEXTBTN, Colours::Grey, WID_SP_FROM), SetFill(1, 0), SetStringTip(STR_STATION_PICKER_FROM),
		NWidget(WWT_TEXTBTN, Colours::Grey, WID_SP_TO), SetFill(1, 0), SetStringTip(STR_STATION_PICKER_TO),
	EndContainer(),
	NWidget(WWT_PANEL, Colours::Grey),
		NWidget(NWID_VERTICAL), SetPIP(0, WidgetDimensions::unscaled.vsep_normal, 0), SetPadding(WidgetDimensions::unscaled.picker),
			NWidget(WWT_EMPTY, Colours::Invalid, WID_SP_LIST), SetFill(1, 0), SetToolTip(STR_STATION_PICKER_LIST_TOOLTIP),
			NWidget(WWT_EMPTY, Colours::Invalid, WID_SP_TEXT), SetFill(1, 0),
			NWidget(WWT_TEXT, Colours::Invalid, WID_SP_ROOM), SetFill(1, 0),
			NWidgetFunction(MakeStationPickerButtons),
		EndContainer(),
	EndContainer(),
};

/** Window definition for the window to choose stations. */
static WindowDesc _station_picker_desc(
	WindowPosition::Automatic, {}, 0, 0,
	WindowClass::TrainPlanner, WindowClass::None,
	{},
	_nested_station_picker_widgets
);

/**
 * Let the player choose the stations of a new line.
 * @param parent The window with the line. It has to exist as long as this one.
 * @param from Where to load.
 * @param to Where to unload.
 * @param weights What is important for the line.
 * @param options Where the choice is stored.
 * @param on_change Called after each change.
 */
void ShowStationPicker(Window *parent, TileIndex from, TileIndex to, RouteWeights weights, RouteOptions &options, std::function<void()> on_change)
{
	CloseWindowById(WindowClass::TrainPlanner, StationPickerWindow::NUMBER);
	new StationPickerWindow(_station_picker_desc, parent, from, to, weights, options, std::move(on_change));
}
