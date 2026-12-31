/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

/** @file overtaking_gui.cpp Window that shows a second track where fast trains can pass slow ones. */

#include "stdafx.h"
#include "company_base.h"
#include "company_func.h"
#include "gfx_func.h"
#include "openttd.h"
#include "overtaking.h"
#include "strings_func.h"
#include "timer/timer.h"
#include "timer/timer_window.h"
#include "touch_func.h"
#include "track_func.h"
#include "train.h"
#include "train_planner_build.h"
#include "vehicle_func.h"
#include "viewport_func.h"
#include "window_func.h"
#include "window_gui.h"
#include "zoom_func.h"

#include "widgets/overtaking_widget.h"

#include "table/strings.h"

#include "safeguards.h"

/** Window that shows the second track, and lets the player build it. */
struct OvertakingWindow : Window {
	OvertakingPlan plan; ///< What to build.
	std::string text; ///< What it is good for.
	bool building = false; ///< Whether it is being built.

	OvertakingWindow(WindowDesc &desc, const OvertakingPlan &plan) : Window(desc), plan(plan)
	{
		this->text = GetString(STR_OVERTAKING_TEXT, plan.fast, PackVelocity(plan.fast_speed, VehicleType::Train), plan.slow, PackVelocity(plan.slow_speed, VehicleType::Train), plan.length, plan.price);
		this->InitNested(OVERTAKING_NUMBER);
		std::map<TileIndex, bool> tiles;
		std::map<TileIndex, Track> tracks;
		for (const RoutePiece &piece : plan.track.pieces) {
			TileIndex first{piece.cell}, last{piece.end};
			if (piece.kind == RoutePieceKind::Track) {
				tiles[first] = false;
				tracks[first] = TrackdirToTrack(piece.trackdir);
			} else {
				for (TileIndex tile : TileArea(first, last)) tiles[tile] = false;
				tiles[first] = tiles[last] = true;
			}
		}
		SetViewportPlannedTiles(std::move(tiles), std::move(tracks));
		ScrollMainWindowToTile(plan.middle);
	}

	void Close([[maybe_unused]] int data = 0) override
	{
		SetViewportPlannedTiles({});
		this->Window::Close();
	}

	void UpdateWidgetSize(WidgetID widget, Dimension &size, [[maybe_unused]] const Dimension &padding, [[maybe_unused]] Dimension &fill, [[maybe_unused]] Dimension &resize) override
	{
		if (widget == WID_OT_TEXT) {
			size.width = std::min<uint>(ScaleGUITrad(280), _screen.width - TouchDp(24));
			size.height = GetStringHeight(this->text, size.width);
		} else if (widget == WID_OT_BUILD || widget == WID_OT_CANCEL) {
			size.height = std::max<uint>(size.height, TouchDp(36));
		}
	}

	void DrawWidget(const Rect &r, WidgetID widget) const override
	{
		if (widget == WID_OT_TEXT) DrawStringMultiLine(r, this->text, TextColour::Black);
	}

	void OnClick([[maybe_unused]] Point pt, WidgetID widget, [[maybe_unused]] int click_count) override
	{
		if (widget == WID_OT_CANCEL) {
			this->Close();
		} else if (widget == WID_OT_BUILD && !this->building && BuildPlannedTrack(this->plan.track, this->plan.price)) {
			this->building = true;
			this->DisableWidget(WID_OT_BUILD);
			this->SetDirty();
		}
	}

	const IntervalTimer<TimerWindow> refresh_interval = {std::chrono::milliseconds(100), [this](auto) {
		if (this->building && !IsBuyingTrain()) this->Close();
	}};
};

static constexpr std::initializer_list<NWidgetPart> _nested_overtaking_widgets = {
	NWidget(NWID_HORIZONTAL),
		NWidget(WWT_CLOSEBOX, Colours::Grey),
		NWidget(WWT_CAPTION, Colours::Grey), SetStringTip(STR_OVERTAKING_CAPTION, STR_TOOLTIP_WINDOW_TITLE_DRAG_THIS),
	EndContainer(),
	NWidget(WWT_PANEL, Colours::Grey), SetFill(1, 1),
		NWidget(WWT_EMPTY, Colours::Invalid, WID_OT_TEXT), SetFill(1, 1), SetPadding(WidgetDimensions::unscaled.picker),
	EndContainer(),
	NWidget(NWID_HORIZONTAL, NWidContainerFlag::EqualSize),
		NWidget(WWT_PUSHTXTBTN, Colours::Grey, WID_OT_CANCEL), SetFill(1, 0), SetStringTip(STR_OVERTAKING_CANCEL),
		NWidget(WWT_PUSHTXTBTN, Colours::Grey, WID_OT_BUILD), SetFill(1, 0), SetStringTip(STR_ROUTE_PLANNER_BUILD, STR_OVERTAKING_BUILD_TOOLTIP),
	EndContainer(),
};

/** Window definition for the second track. */
static WindowDesc _overtaking_desc(
	WindowPosition::Automatic, {}, 0, 0,
	WindowClass::TrainPlanner, WindowClass::None,
	{},
	_nested_overtaking_widgets
);

/** Show a second track, before it is built. */
void ShowOvertakingWindow(const OvertakingPlan &plan)
{
	if (!Train::IsValidID(plan.fast) || !Train::IsValidID(plan.slow)) return;
	OvertakingPlan copy = plan; // It may belong to a window that is closed now.
	/* These show something else on the map. */
	CloseWindowByClass(WindowClass::TrainPlanner);
	CloseWindowByClass(WindowClass::Trouble);
	if (UsePhoneInterface()) {
		CloseWindowById(WindowClass::News, 0);
		CloseWindowByClass(WindowClass::Advisor);
	}
	new OvertakingWindow(_overtaking_desc, copy);
}
