/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

/** @file touch_gui.cpp Playing the game directly with the fingers. */

#include "stdafx.h"
#include "touch_dock.h"
#include "touch_func.h"
#include "view3d.h"
#include "gfx_func.h"
#include "gui.h"
#include "landscape.h"
#include "core/geometry_func.hpp"
#include "progress.h"
#include "openttd.h"
#include "strings_func.h"
#include "tilehighlight_func.h"
#include "vehicle_gui.h"
#include "viewport_func.h"
#include "window_func.h"
#include "window_gui.h"
#include "zoom_func.h"
#ifdef __ANDROID__
#	include "os/android/android.h"
#endif

#include "widgets/smallmap_widget.h"

#include "table/strings.h"

#include "safeguards.h"

TouchState _touch;

/** Whether the menus are in a dock made for phones, instead of toolbars. */
bool UsePhoneInterface()
{
	return _touch.ui && _game_mode == GameMode::Normal;
}

/** Give a short buzz, so the player knows holding the finger still did something. */
static void Buzz()
{
#ifdef __ANDROID__
	AndroidHapticTick();
#endif
}

/** Whether the mouse cursor is not to be drawn, because the player points with the finger. */
bool HideMouseCursor()
{
	/* Do show what is being dragged, like a vehicle in a depot. */
	return _touch.active && _special_mouse_mode != SpecialMouseMode::DragDrop;
}

/** Whether a tool that works on the map is selected. */
bool HasTouchTool()
{
	return (_thd.place_mode & (HT_DRAG_MASK | HT_VEHICLE)) != HT_NONE;
}

/** Whether a widget does something when clicking it. */
static bool IsClickable(const Window *w, const NWidgetCore *nwid)
{
	if (nwid == nullptr || nwid->IsDisabled()) return false;
	switch (nwid->type) {
		case WWT_CLOSEBOX:
		case WWT_STICKYBOX:
		case WWT_SHADEBOX:
		case WWT_DEFSIZEBOX:
		case WWT_RESIZEBOX:
		case NWID_VSCROLLBAR:
		case NWID_HSCROLLBAR:
			return true;

		case WWT_PUSHBTN:
		case WWT_IMGBTN:
		case WWT_PUSHIMGBTN:
		case WWT_IMGBTN_2:
		case WWT_TEXTBTN:
		case WWT_PUSHTXTBTN:
		case WWT_TEXTBTN_2:
		case WWT_IMGTEXTBTN:
		case WWT_PUSHIMGTEXTBTN:
		case WWT_BOOLBTN:
		case WWT_ARROWBTN:
		case WWT_PUSHARROWBTN:
		case WWT_EDITBOX:
		case WWT_DROPDOWN:
		case NWID_BUTTON_DROPDOWN:
		case NWID_PUSHBUTTON_DROPDOWN:
			return nwid->GetIndex() >= 0 && !w->IsShaded();

		default:
			return false;
	}
}

/** Offsets to look for something to click around the finger, nearest first. */
static constexpr std::array<std::pair<float, float>, 8> SNAP_DIRECTIONS{{{0, -1}, {0, 1}, {-1, 0}, {1, 0}, {-0.7f, -0.7f}, {0.7f, -0.7f}, {-0.7f, 0.7f}, {0.7f, 0.7f}}};

/**
 * Correct for the imprecision of fingers: when nothing clickable is right
 * under the finger, but there is something right next to it, use that.
 * @param x Horizontal position of the finger.
 * @param y Vertical position of the finger.
 * @return The position to click.
 */
static Point SnapToTarget(float x, float y)
{
	Point pt = {Clamp(static_cast<int>(x), 0, _screen.width - 1), Clamp(static_cast<int>(y), 0, _screen.height - 1)};
	Window *w = FindWindowFromPt(pt.x, pt.y);
	if (w == nullptr) return pt;

	const Viewport *vp = IsPtInWindowViewport(w, pt.x, pt.y);
	if (vp != nullptr) {
		/* Moving vehicles are especially hard to hit. */
		if (HasTouchTool() || CheckClickOnVehicle(*vp, pt.x, pt.y) != nullptr) return pt;
		for (float radius : {6.0f, 12.0f}) {
			for (const auto &[dx, dy] : SNAP_DIRECTIONS) {
				Point near = {static_cast<int>(pt.x + dx * radius * _touch.density), static_cast<int>(pt.y + dy * radius * _touch.density)};
				if (FindWindowFromPt(near.x, near.y) == w && CheckClickOnVehicle(*vp, near.x, near.y) != nullptr) return near;
			}
		}
		return pt;
	}

	const NWidgetCore *nwid = w->nested_root->GetWidgetFromPos(pt.x - w->left, pt.y - w->top);
	/* Lists and the like handle clicks themselves. */
	if (IsClickable(w, nwid) || (nwid != nullptr && nwid->GetIndex() >= 0 && nwid->type != WWT_PANEL && nwid->type != WWT_TEXT && nwid->type != WWT_LABEL && nwid->type != WWT_FRAME)) return pt;
	if (nwid != nullptr && (nwid->GetScrollbarIndex() >= 0 || nwid->type == WWT_CAPTION)) return pt;

	for (float radius : {4.0f, 8.0f, 12.0f}) {
		for (const auto &[dx, dy] : SNAP_DIRECTIONS) {
			Point near = {static_cast<int>(pt.x + dx * radius * _touch.density), static_cast<int>(pt.y + dy * radius * _touch.density)};
			if (FindWindowFromPt(near.x, near.y) != w) continue;
			if (IsClickable(w, w->nested_root->GetWidgetFromPos(near.x - w->left, near.y - w->top))) return near;
		}
	}
	return pt;
}

/** Get the scrollbar a widget is scrolled with, if there is anything to scroll. */
static Scrollbar *GetUsedScrollbar(Window *w, const NWidgetCore *nwid)
{
	if (nwid == nullptr || nwid->GetScrollbarIndex() < 0) return nullptr;
	Scrollbar *sb = w->GetScrollbar(nwid->GetScrollbarIndex());
	return sb != nullptr && sb->GetCapacity() > 0 && sb->GetCount() > sb->GetCapacity() ? sb : nullptr;
}

/** Get the tile at a position of the main window, or \c INVALID_TILE. */
static TileIndex GetTileAt(float x, float y, bool clamp_to_map)
{
	const Window *w = GetMainWindow();
	if (w == nullptr || w->viewport == nullptr) return INVALID_TILE;
	Point pt = TranslateXYToTileCoord(*w->viewport, static_cast<int>(x), static_cast<int>(y), clamp_to_map);
	return pt.x < 0 ? INVALID_TILE : TileVirtXY(pt.x, pt.y);
}

/**
 * Find something on the map that a finger can move, right under it or close to it.
 * @return The window it belongs to and its tile.
 */
static std::pair<Window *, TileIndex> FindMapHandle(float x, float y)
{
	auto find = [](float x, float y) -> std::pair<Window *, TileIndex> {
		TileIndex tile = GetTileAt(x, y, false);
		if (tile == INVALID_TILE) return {nullptr, INVALID_TILE};
		for (Window *w : Window::IterateFromFront()) {
			if (w->IsMapHandle(tile)) return {w, tile};
		}
		return {nullptr, INVALID_TILE};
	};

	if (auto found = find(x, y); found.first != nullptr) return found;
	for (float radius : {7.0f, 14.0f}) {
		for (const auto &[dx, dy] : SNAP_DIRECTIONS) {
			if (auto found = find(x + dx * radius * _touch.density, y + dy * radius * _touch.density); found.first != nullptr) return found;
		}
	}
	return {nullptr, INVALID_TILE};
}

/** Get the window with something that is moved on the map. */
static Window *GetHandleWindow()
{
	for (Window *w : Window::Iterate()) {
		if (w->flags.Test(WindowFlag::MapHandle)) return w;
	}
	return nullptr;
}

void GameTouchHost::GrabHandle(float x, float y)
{
	auto [w, tile] = FindMapHandle(x, y);
	if (w == nullptr) return;
	w->flags.Set(WindowFlag::MapHandle);
	w->OnMapHandleGrab(tile);
}

void GameTouchHost::MoveHandle(float x, float y)
{
	Window *w = GetHandleWindow();
	if (w == nullptr) return;
	TileIndex tile = GetTileAt(x, y, true);
	if (tile != INVALID_TILE) w->OnMapHandleMove(tile);
}

void GameTouchHost::DropHandle(bool keep)
{
	Window *w = GetHandleWindow();
	if (w == nullptr) return;
	w->flags.Reset(WindowFlag::MapHandle);
	w->OnMapHandleDrop(keep);
}

TouchTarget GameTouchHost::Classify(float x, float y)
{
	Point pt = SnapToTarget(x, y);
	Window *w = FindWindowFromPt(pt.x, pt.y);
	if (w == nullptr) return TouchTarget::None;

	if (IsPtInWindowViewport(w, pt.x, pt.y) != nullptr) {
		if (_game_mode == GameMode::Menu || HasModalProgress()) return TouchTarget::None;
		if (HasTouchTool()) {
			const Window *tool = _thd.GetCallbackWnd();
			if (tool != nullptr && tool->IsMapPicker()) return TouchTarget::Map;
			return tool != nullptr && tool->IsPointPlacement() ? TouchTarget::PointTool : TouchTarget::DrawTool;
		}
		if (w == GetMainWindow() && FindMapHandle(x, y).first != nullptr) return TouchTarget::Handle;
		return w->flags.Test(WindowFlag::DisableVpScroll) ? TouchTarget::Window : TouchTarget::Map;
	}

	const NWidgetCore *nwid = w->nested_root->GetWidgetFromPos(pt.x - w->left, pt.y - w->top);
	if (nwid == nullptr || nwid->IsDisabled()) return TouchTarget::Window;
	if (w->window_class == WindowClass::SmallMap && nwid->GetIndex() == WID_SM_MAP) return TouchTarget::Map;

	switch (nwid->type) {
		case NWID_VSCROLLBAR:
		case NWID_HSCROLLBAR:
		case WWT_RESIZEBOX:
			return TouchTarget::Grab;

		case WWT_EMPTY:
			/* Used for things like sliders. */
			if (nwid->GetIndex() >= 0 && nwid->GetScrollbarIndex() < 0) return TouchTarget::Grab;
			break;

		default:
			break;
	}
	return GetUsedScrollbar(w, nwid) != nullptr ? TouchTarget::List : TouchTarget::Window;
}

void GameTouchHost::MoveCursor(float x, float y)
{
	_cursor.UpdateCursorPosition(Clamp(static_cast<int>(x), 0, _screen.width - 1), Clamp(static_cast<int>(y), 0, _screen.height - 1));
	HandleMouseEvents();
}

void GameTouchHost::Hover(float x, float y)
{
	this->MoveCursor(x, y);
}

void GameTouchHost::BeginAim()
{
	if (IsPlacePointHeld()) VpCancelPlaceSizing(); // Choose another place.
}

void GameTouchHost::Press(float x, float y)
{
	Point pt = SnapToTarget(x, y);
	if (IsPlaceSizingHeld() && FindWindowFromPt(pt.x, pt.y) == GetMainWindow()) VpCancelPlaceSizing(); // Draw it again.
	this->MoveCursor(pt.x, pt.y);
	_left_button_down = true;
	_left_button_clicked = false;
	HandleMouseEvents();
}

void GameTouchHost::Drag(float x, float y)
{
	this->MoveCursor(x, y);
}

void GameTouchHost::Release()
{
	/* Fingers are not precise: show what was drawn and what it costs, before building it. */
	if (UsePhoneInterface() && !_touch.estimate && (IsPlacePointHeld() || (!IsPlaceSizingHeld() && VpHoldPlaceSizing()))) {
		_touch.price = VpEstimatePlaceSizing();
	}
	this->FinishPress();
}

/** Release the left button. */
void GameTouchHost::FinishPress()
{
	_left_button_down = false;
	_left_button_clicked = false;
	HandleMouseEvents();
}

void GameTouchHost::CancelPress()
{
	VpCancelPlaceSizing();
	this->FinishPress();
}

void GameTouchHost::Tap(float x, float y)
{
	Point pt = SnapToTarget(x, y);
	if (IsPlaceSizingHeld() && !IsPlacePointHeld() && FindWindowFromPt(pt.x, pt.y) == GetMainWindow()) {
		VpCancelPlaceSizing();
		return;
	}
	if (this->Classify(x, y) == TouchTarget::Handle) {
		auto [handle, tile] = FindMapHandle(x, y);
		handle->OnMapHandleTap(tile);
		return;
	}
	this->Press(x, y);
	this->Release();
}

void GameTouchHost::GrabWindow(float x, float y)
{
	_cursor.UpdateCursorPosition(static_cast<int>(x), static_cast<int>(y));
	_left_button_down = true;
	_left_button_clicked = true; // The button under the finger is not to be clicked.
	Window *w = FindWindowFromPt(_cursor.pos.x, _cursor.pos.y);
	if (w != nullptr && w->nested_root->GetWidgetOfType(WWT_CAPTION) != nullptr) StartWindowDrag(w);
}

void GameTouchHost::LongPress(float x, float y)
{
	Point pt = SnapToTarget(x, y);
	this->MoveCursor(pt.x, pt.y);
	Window *w = FindWindowFromPt(pt.x, pt.y);
	if (w == nullptr) return;

	if (IsPtInWindowViewport(w, pt.x, pt.y) != nullptr) {
		if (w != GetMainWindow() || _game_mode == GameMode::Menu) return;
		Point tile_pt = GetTileBelowCursor();
		if (tile_pt.x == -1) return;
		Buzz();
		ShowLandInfo(TileVirtXY(tile_pt.x, tile_pt.y));
		return;
	}
	if (w->window_class == WindowClass::SmallMap && this->Classify(x, y) == TouchTarget::Map) return;

	Buzz();
	_right_button_down = true;
	_right_button_clicked = true;
	HandleMouseEvents();
}

void GameTouchHost::EndLongPress()
{
	_right_button_down = false;
	HandleMouseEvents();
}

void GameTouchHost::StartAiming(float x, float y)
{
	this->BeginAim();
	Buzz();
	this->MoveCursor(x, y);
}

void GameTouchHost::BeginPan(float x, float y)
{
	/* What is scrolled is what is under the cursor, so leave the cursor there while scrolling. */
	this->MoveCursor(x, y);
	this->pan_rest_x = this->pan_rest_y = 0;
	this->pan_3d = IsMainView3D() && FindWindowFromPt(_cursor.pos.x, _cursor.pos.y) == GetMainWindow();
	this->pan_x = x;
	this->pan_y = y;
}

void GameTouchHost::Pan(float dx, float dy)
{
	if (this->pan_3d) {
		if (!IsMainView3D() || _game_mode == GameMode::Menu || HasModalProgress()) return;
		const Camera3D &c = _view3d.camera;
		if (!IsInsideMM(static_cast<int>(this->pan_x + dx), 0, c.width) || !IsInsideMM(static_cast<int>(this->pan_y + dy), 0, c.height)) {
			/* Still moving after the finger was lifted. */
			this->pan_x = c.width / 2.0f;
			this->pan_y = c.height / 2.0f;
		}
		View3DPan(this->pan_x, this->pan_y, this->pan_x + dx, this->pan_y + dy);
		this->pan_x += dx;
		this->pan_y += dy;
		return;
	}

	this->pan_rest_x += dx;
	this->pan_rest_y += dy;
	Point delta = {static_cast<int>(this->pan_rest_x), static_cast<int>(this->pan_rest_y)};
	if (delta.x == 0 && delta.y == 0) return;
	this->pan_rest_x -= delta.x;
	this->pan_rest_y -= delta.y;
	HandleTouchPan(delta);
}

bool GameTouchHost::Twist(float scale, float angle, float x, float y)
{
	if (!this->pan_3d) return false;
	if (IsMainView3D() && _game_mode != GameMode::Menu && !HasModalProgress()) View3DTwist(scale, angle, x, y);
	return true;
}

void GameTouchHost::Zoom(bool in, float x, float y)
{
	this->MoveCursor(x, y);
	HandleTouchZoom(in);
}

void GameTouchHost::BeginListScroll(float x, float y)
{
	this->list_window = nullptr;
	this->list_rest = 0;

	Window *w = FindWindowFromPt(static_cast<int>(x), static_cast<int>(y));
	if (w == nullptr) return;
	const NWidgetCore *nwid = w->nested_root->GetWidgetFromPos(static_cast<int>(x) - w->left, static_cast<int>(y) - w->top);
	const Scrollbar *sb = GetUsedScrollbar(w, nwid);
	if (sb == nullptr) return;

	this->list_window = w;
	this->list_scrollbar = nwid->GetScrollbarIndex();
	this->list_unit = std::max(0.01f, static_cast<float>(nwid->current_y) / sb->GetCapacity());
}

void GameTouchHost::ListScroll(float dy)
{
	/* The window may have been closed or replaced since. */
	Window *found = nullptr;
	for (Window *w : Window::Iterate()) {
		if (w == this->list_window) found = w;
	}
	if (found == nullptr) return;
	const NWidgetScrollbar *nwid = found->GetWidget<NWidgetScrollbar>(this->list_scrollbar);
	Scrollbar *sb = nwid == nullptr ? nullptr : found->GetScrollbar(this->list_scrollbar);
	if (sb == nullptr) return;

	this->list_rest += dy;
	int steps = static_cast<int>(this->list_rest / this->list_unit);
	if (steps == 0) return;
	this->list_rest -= steps * this->list_unit;
	if (sb->SetPosition(sb->GetPosition() - steps)) {
		found->OnScrollbarScroll(this->list_scrollbar);
		found->SetDirty();
	}
}

/**
 * Switch between an interface for fingers and the desktop interface.
 * @param enable Whether to adjust the interface to fingers.
 */
void SetTouchInterface(bool enable)
{
	if (_touch.ui == enable) return;
	_touch.ui = enable;
	_touch.active = false;

	/* The toolbars are different. */
	bool vital = FindWindowById(WindowClass::MainToolbar, 0) != nullptr;
	if (vital) HideVitalWindows();
	AdjustGUIZoom(false);
	if (vital) ShowVitalWindows();
	ReInitAllWindows(true);
}
