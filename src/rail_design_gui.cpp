/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

/** @file rail_design_gui.cpp Window to select ready-made layouts of stations and junctions. */

#include "stdafx.h"
#include "core/backup_type.hpp"
#include "core/geometry_func.hpp"
#include "dropdown_func.h"
#include "dropdown_type.h"
#include "gfx_func.h"
#include "palette_func.h"
#include "picker_gui.h"
#include "rail_design_build.h"
#include "rail_design_gui.h"
#include "settings_type.h"
#include "sound_func.h"
#include "strings_func.h"
#include "tilehighlight_func.h"
#include "touch_func.h"
#include "track_func.h"
#include "viewport_func.h"
#include "window_func.h"
#include "window_gui.h"
#include "zoom_func.h"

#include "widgets/rail_design_widget.h"

#include "table/strings.h"

#include "safeguards.h"

static RailDesignSpec _rail_design; ///< The last choices of the player.

/**
 * Build the selected layout.
 * @param tile The northern corner.
 * @param railtype The type of rails to use.
 */
void PlaceRailDesign(TileIndex tile, RailType railtype)
{
	BuildRailDesign(tile, railtype, _rail_design);
	if (!_shift_pressed && !_settings_client.gui.persistent_buildingtools) ResetObjectToPlace();
}

/**
 * Draw a layout like it will look on the map.
 * @param r Where.
 * @param design The layout.
 */
void DrawRailDesign(const Rect &r, const RailDesign &design)
{
	GfxFillRect(r, PC_GRASS_LAND);

	/* Leave a tile around the layout for the arrows. */
	int size = design.width + design.height + 2;
	double half_width = std::min<double>(static_cast<double>(r.Width()) / size, 2.0 * r.Height() / size);
	double half_height = half_width / 2;
	double origin_x = r.left + (r.Width() - (design.height - design.width) * half_width) / 2;
	double origin_y = r.top + (r.Height() - (design.width + design.height) * half_height) / 2;

	auto pos = [&](double x, double y) -> Point {
		return {static_cast<int>(origin_x + (y - x) * half_width), static_cast<int>(origin_y + (x + y) * half_height)};
	};
	auto side = [&](int x, int y, DiagDirection d, double distance = 0.5) -> Point {
		static constexpr std::pair<int, int> offset[] = {{-1, 0}, {0, 1}, {1, 0}, {0, -1}};
		auto [dx, dy] = offset[to_underlying(d)];
		return pos(x + 0.5 + dx * distance, y + 0.5 + dy * distance);
	};
	auto tile = [&](int x, int y, PixelColour colour) {
		std::array<Point, 4> shape{pos(x, y), pos(x, y + 1), pos(x + 1, y + 1), pos(x + 1, y)};
		GfxFillPolygon(shape, colour);
	};
	int line = std::max(1, static_cast<int>(half_width / 6));

	for (const RailDesignTile &t : design.tiles) {
		if (t.platform) tile(t.x, t.y, PC_GREY);
		if (t.depot != DiagDirection::Invalid) tile(t.x, t.y, PC_DARK_RED);
	}
	for (const RailDesignTile &t : design.tiles) {
		for (Track track : t.tracks) {
			Point a = side(t.x, t.y, TrackdirToExitdir(TrackToTrackdir(track)));
			Point b = side(t.x, t.y, TrackdirToExitdir(ReverseTrackdir(TrackToTrackdir(track))));
			GfxDrawLine(a.x, a.y, b.x, b.y, PC_BLACK, line);
		}
	}

	for (const RailDesignBridge &b : design.bridges) {
		bool along_x = b.y1 == b.y2;
		Point from = side(b.x1, b.y1, along_x ? DiagDirection::NE : DiagDirection::NW), to = side(b.x2, b.y2, along_x ? DiagDirection::SW : DiagDirection::SE);
		GfxDrawLine(from.x, from.y, to.x, to.y, PC_ORANGE, 3 * line);
		GfxDrawLine(from.x, from.y, to.x, to.y, PC_BLACK, line);
	}

	/** Triangle that points in the direction of the trains. */
	auto arrow = [&](Point from, Point to, PixelColour colour) {
		double dx = to.x - from.x;
		double dy = to.y - from.y;
		std::array<Point, 3> shape{to, {static_cast<int>(from.x - dy * 0.35), static_cast<int>(from.y + dx * 0.35)}, {static_cast<int>(from.x + dy * 0.35), static_cast<int>(from.y - dx * 0.35)}};
		GfxFillPolygon(shape, colour);
	};
	for (const RailDesignTile &t : design.tiles) {
		for (const RailDesignTile::Signal &s : t.signals) {
			DiagDirection d = TrackdirToExitdir(s.trackdir);
			arrow(side(t.x, t.y, d, -0.35), side(t.x, t.y, d, 0.45), PC_RED);
		}
	}
	for (const RailDesignPort &p : design.ports) {
		if (p.exit) arrow(side(p.x, p.y, p.side, 0.7), side(p.x, p.y, p.side, 1.4), PC_WHITE);
		if (p.entrance) arrow(side(p.x, p.y, p.side, 1.4), side(p.x, p.y, p.side, 0.7), PC_YELLOW);
	}
}

/** Window to select a ready-made layout. */
struct RailDesignWindow : public PickerWindowBase {
	RailDesign design; ///< The selected layout.
	int preview_height = ScaleGUITrad(90); ///< Height of the picture; less on small screens.

	RailDesignWindow(WindowDesc &desc, Window *parent) : PickerWindowBase(desc, parent)
	{
		this->design = GetRailDesign(_rail_design);
		this->InitNested(TransportType::Rail);

		/* Take the space that is missing on a small screen from the picture, so all buttons can be reached. */
		int excess = this->top + this->height - (UsePhoneInterface() ? parent->top : GetMainViewBottom());
		if (excess > 0) {
			this->preview_height = std::max(ScaleGUITrad(40), this->preview_height - excess);
			this->ReInit();
			if (UsePhoneInterface()) {
				this->SetDirty();
				this->top = std::max(GetMainViewTop(), parent->top - this->height);
			}
		}
		this->Update();
	}

	/** Something else was selected. */
	void Update()
	{
		this->design = GetRailDesign(_rail_design);
		SetTileSelectSize(this->design.width, this->design.height);

		this->SetWidgetDisabledState(WID_RD_TRACKS_LESS, !RailDesignSpec{_rail_design}.ChangeTracks(-1));
		this->SetWidgetDisabledState(WID_RD_TRACKS_MORE, !RailDesignSpec{_rail_design}.ChangeTracks(1));
		this->SetWidgetDisabledState(WID_RD_LENGTH_LESS, !_rail_design.HasLength() || _rail_design.length <= 1);
		this->SetWidgetDisabledState(WID_RD_LENGTH_MORE, !_rail_design.HasLength() || _rail_design.length >= RailDesignSpec::MAX_LENGTH);
		this->SetWidgetLoweredState(WID_RD_FLIP, _rail_design.flipped);
		this->SetDirty();
	}

	std::string GetWidgetString(WidgetID widget, StringID stringid) const override
	{
		switch (widget) {
			case WID_RD_TYPE: return GetString(STR_RAIL_DESIGN_NAME_TERMINUS + to_underlying(_rail_design.type));
			case WID_RD_TRACKS:
				if (!_rail_design.HasTracks()) return {};
				return GetString(_rail_design.type == RailDesignType::DriveThrough ? STR_RAIL_DESIGN_TRACKS_PER_DIRECTION : STR_RAIL_DESIGN_TRACKS, _rail_design.GetTracks());
			case WID_RD_LENGTH:
				if (!_rail_design.HasLength()) return {};
				return GetString(STR_RAIL_DESIGN_LENGTH, _rail_design.length);
			default: return this->Window::GetWidgetString(widget, stringid);
		}
	}

	void UpdateWidgetSize(WidgetID widget, Dimension &size, const Dimension &padding, [[maybe_unused]] Dimension &fill, [[maybe_unused]] Dimension &resize) override
	{
		switch (widget) {
			case WID_RD_TYPE:
				for (uint i = 0; i < to_underlying(RailDesignType::End); i++) {
					Dimension d = GetStringBoundingBox(STR_RAIL_DESIGN_NAME_TERMINUS + i);
					size = maxdim(size, {d.width + padding.width, d.height + padding.height});
				}
				break;

			case WID_RD_PREVIEW:
				size.width = std::max<uint>(size.width, ScaleGUITrad(210));
				size.height = std::max<uint>(size.height, this->preview_height);
				break;

			case WID_RD_TEXT: {
				uint height = 0;
				for (uint i = 0; i < to_underlying(RailDesignType::End); i++) {
					height = std::max<uint>(height, GetStringHeight(STR_RAIL_DESIGN_TEXT_TERMINUS + i, ScaleGUITrad(210)));
				}
				size.height = std::max(size.height, height);
				break;
			}

			case WID_RD_TRACKS:
				size.width = std::max({size.width, GetStringBoundingBox(GetString(STR_RAIL_DESIGN_TRACKS, 88)).width, GetStringBoundingBox(GetString(STR_RAIL_DESIGN_TRACKS_PER_DIRECTION, 88)).width});
				break;

			case WID_RD_LENGTH:
				size.width = std::max(size.width, GetStringBoundingBox(GetString(STR_RAIL_DESIGN_LENGTH, 88)).width);
				break;
		}
	}

	void DrawWidget(const Rect &r, WidgetID widget) const override
	{
		switch (widget) {
			case WID_RD_PREVIEW: {
				DrawPixelInfo tmp_dpi;
				Rect ir = r.Shrink(WidgetDimensions::scaled.bevel);
				if (!FillDrawPixelInfo(&tmp_dpi, ir)) break;
				AutoRestoreBackup dpi_backup(_cur_dpi, &tmp_dpi);
				DrawRailDesign(ir.Translate(-ir.left, -ir.top), this->design);
				break;
			}

			case WID_RD_TEXT:
				DrawStringMultiLine(r, STR_RAIL_DESIGN_TEXT_TERMINUS + to_underlying(_rail_design.type));
				break;
		}
	}

	void OnClick([[maybe_unused]] Point pt, WidgetID widget, [[maybe_unused]] int click_count) override
	{
		switch (widget) {
			case WID_RD_TYPE: {
				DropDownList list;
				/* Stations first. */
				for (bool station : {true, false}) {
					for (uint i = 0; i < to_underlying(RailDesignType::End); i++) {
						if (RailDesignSpec{static_cast<RailDesignType>(i)}.IsStation() == station) list.push_back(MakeDropDownListStringItem(STR_RAIL_DESIGN_NAME_TERMINUS + i, i));
					}
				}
				ShowDropDownList(this, std::move(list), to_underlying(_rail_design.type), WID_RD_TYPE);
				return;
			}

			case WID_RD_TRACKS_LESS: _rail_design.ChangeTracks(-1); break;
			case WID_RD_TRACKS_MORE: _rail_design.ChangeTracks(1); break;
			case WID_RD_LENGTH_LESS: _rail_design.length--; break;
			case WID_RD_LENGTH_MORE: _rail_design.length++; break;
			case WID_RD_ROTATE: _rail_design.rotation = (_rail_design.rotation + 1) % 4; break;
			case WID_RD_FLIP: _rail_design.flipped = !_rail_design.flipped; break;
			default: return;
		}
		SndClickBeep();
		this->Update();
	}

	void OnDropdownSelect(WidgetID widget, int index, [[maybe_unused]] int click_result) override
	{
		if (widget != WID_RD_TYPE) return;
		_rail_design.type = static_cast<RailDesignType>(index);
		this->Update();
	}
};

/** Nested widgets of the window to select a ready-made layout. */
static constexpr std::initializer_list<NWidgetPart> _nested_rail_design_widgets = {
	NWidget(NWID_HORIZONTAL),
		NWidget(WWT_CLOSEBOX, Colours::DarkGreen),
		NWidget(WWT_CAPTION, Colours::DarkGreen), SetStringTip(STR_RAIL_DESIGN_CAPTION, STR_TOOLTIP_WINDOW_TITLE_DRAG_THIS),
	EndContainer(),
	NWidget(WWT_PANEL, Colours::DarkGreen),
		NWidget(NWID_VERTICAL), SetPIP(0, WidgetDimensions::unscaled.vsep_normal, 0), SetPadding(WidgetDimensions::unscaled.picker),
			NWidget(WWT_DROPDOWN, Colours::Grey, WID_RD_TYPE), SetFill(1, 0), SetToolTip(STR_RAIL_DESIGN_TYPE_TOOLTIP),
			NWidget(WWT_PANEL, Colours::Grey, WID_RD_PREVIEW), SetFill(1, 0), SetToolTip(STR_RAIL_DESIGN_PREVIEW_TOOLTIP), EndContainer(),
			NWidget(WWT_EMPTY, Colours::Invalid, WID_RD_TEXT), SetFill(1, 0),
			NWidget(NWID_HORIZONTAL),
				NWidget(WWT_TEXT, Colours::Invalid, WID_RD_TRACKS), SetFill(1, 1),
				NWidget(WWT_PUSHTXTBTN, Colours::Grey, WID_RD_TRACKS_LESS), SetMinimalSize(30, 14), SetStringTip(STR_RAIL_DESIGN_LESS, STR_RAIL_DESIGN_TRACKS_TOOLTIP),
				NWidget(WWT_PUSHTXTBTN, Colours::Grey, WID_RD_TRACKS_MORE), SetMinimalSize(30, 14), SetStringTip(STR_RAIL_DESIGN_MORE, STR_RAIL_DESIGN_TRACKS_TOOLTIP),
			EndContainer(),
			NWidget(NWID_HORIZONTAL),
				NWidget(WWT_TEXT, Colours::Invalid, WID_RD_LENGTH), SetFill(1, 1),
				NWidget(WWT_PUSHTXTBTN, Colours::Grey, WID_RD_LENGTH_LESS), SetMinimalSize(30, 14), SetStringTip(STR_RAIL_DESIGN_LESS, STR_RAIL_DESIGN_LENGTH_TOOLTIP),
				NWidget(WWT_PUSHTXTBTN, Colours::Grey, WID_RD_LENGTH_MORE), SetMinimalSize(30, 14), SetStringTip(STR_RAIL_DESIGN_MORE, STR_RAIL_DESIGN_LENGTH_TOOLTIP),
			EndContainer(),
			NWidget(NWID_HORIZONTAL, NWidContainerFlag::EqualSize),
				NWidget(WWT_PUSHTXTBTN, Colours::Grey, WID_RD_ROTATE), SetFill(1, 0), SetStringTip(STR_RAIL_DESIGN_ROTATE, STR_RAIL_DESIGN_ROTATE_TOOLTIP),
				NWidget(WWT_TEXTBTN, Colours::Grey, WID_RD_FLIP), SetFill(1, 0), SetStringTip(STR_RAIL_DESIGN_FLIP, STR_RAIL_DESIGN_FLIP_TOOLTIP),
			EndContainer(),
		EndContainer(),
	EndContainer(),
};

/** Window definition for the window to select a ready-made layout. */
static WindowDesc _rail_design_desc(
	WindowPosition::Automatic, {}, 0, 0,
	WindowClass::BuildDepot, WindowClass::BuildToolbar,
	WindowDefaultFlag::Construction,
	_nested_rail_design_widgets
);

/**
 * Let the player select a ready-made layout.
 * @param parent The rail toolbar.
 */
void ShowRailDesignPicker(Window *parent)
{
	new RailDesignWindow(_rail_design_desc, parent);
}
