/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

/** @file touch_draw.cpp Drawing of the interface for phones: panels with round corners and line icons. */

#include "stdafx.h"
#include "touch_draw.h"
#include "blitter/factory.hpp"
#include "core/math_func.hpp"
#include "gfx_func.h"
#include "palette_func.h"
#include "video/video_driver.hpp"
#include "view3d.h"

#include <cmath>

#include "safeguards.h"

/**
 * Blend a shape into what is being drawn.
 * @param r Bounds of the shape.
 * @param colour Its colour.
 * @param coverage Function that tells how much of the pixel at (x, y) is covered, from 0 to 1.
 */
template <typename Tcoverage>
static void BlendShape(const Rect &r, Colour colour, Tcoverage coverage)
{
	const DrawPixelInfo *dpi = _cur_dpi;
	Blitter *blitter = BlitterFactory::GetCurrentBlitter();
	if (dpi->zoom != ZoomLevel::Min) return;

	int left = std::max(r.left, dpi->left), right = std::min(r.right, dpi->left + dpi->width - 1);
	int top = std::max(r.top, dpi->top), bottom = std::min(r.bottom, dpi->top + dpi->height - 1);
	if (left > right || top > bottom) return;

	if (blitter->GetScreenDepth() != 32) {
		PixelColour nearest{GetNearestColourIndex(colour)};
		for (int y = top; y <= bottom; y++) {
			void *dst = blitter->MoveTo(dpi->dst_ptr, left - dpi->left, y - dpi->top);
			for (int x = left; x <= right; x++) {
				if (coverage(x, y) >= 0.5f) blitter->SetPixel(dst, x - left, 0, nearest);
			}
		}
		return;
	}

	/* The palette animation of what was there before has to go as well, when drawing to the screen. */
	uint8_t *anim_buffer = _screen_disable_anim ? nullptr : VideoDriver::GetInstance()->GetAnimBuffer();
	int anim_pitch = anim_buffer == nullptr ? 0 : VideoDriver::GetInstance()->GetAnimBufferPitch();

	for (int y = top; y <= bottom; y++) {
		Colour *dst = static_cast<Colour *>(blitter->MoveTo(dpi->dst_ptr, left - dpi->left, y - dpi->top));
		uint8_t *anim = nullptr;
		if (anim_buffer != nullptr) {
			ptrdiff_t offset = dst - static_cast<Colour *>(_screen.dst_ptr);
			anim = anim_buffer + offset / _screen.pitch * anim_pitch + offset % _screen.pitch;
		}
		for (int x = left; x <= right; x++, dst++) {
			float cover = std::min(coverage(x, y), 1.0f);
			if (cover > 0) {
				Colour below = *dst;
				if (anim != nullptr && *anim != 0) below = _cur_palette.palette[*anim];
				float rest = (1 - cover) * below.a / 255.0f;
				float alpha = cover + rest;
				dst->r = static_cast<uint8_t>((colour.r * cover + below.r * rest) / alpha + 0.5f);
				dst->g = static_cast<uint8_t>((colour.g * cover + below.g * rest) / alpha + 0.5f);
				dst->b = static_cast<uint8_t>((colour.b * cover + below.b * rest) / alpha + 0.5f);
				dst->a = static_cast<uint8_t>(alpha * 255 + 0.5f);
				if (anim != nullptr) *anim = 0;
			}
			if (anim != nullptr) anim++;
		}
	}
}

/**
 * Draw a panel with round corners.
 * @param r The panel.
 * @param radius Radius of the corners in pixels.
 * @param colour The colour of the panel.
 */
void DrawTouchPanel(const Rect &r, int radius, Colour colour)
{
	radius = std::min({radius, r.Width() / 2, r.Height() / 2});
	BlendShape(r, colour, [&](int x, int y) {
		int dx = std::max({r.left + radius - x, x - (r.right - radius), 0});
		int dy = std::max({r.top + radius - y, y - (r.bottom - radius), 0});
		if (dx == 0 || dy == 0) return 1.0f;
		return Clamp(radius + 0.5f - std::hypot(static_cast<float>(dx), static_cast<float>(dy)), 0.0f, 1.0f);
	});
}

/**
 * Draw a colour over what is there, without hiding it.
 * @param r The area.
 * @param colour The colour.
 * @param strength How much it hides, from 0 to 1.
 */
void DrawTouchShade(const Rect &r, Colour colour, float strength)
{
	BlendShape(r, colour, [strength](int, int) { return strength; });
}

/**
 * Remove what was drawn before, so the map shows next to round corners.
 * @param r The area.
 */
void ClearTouchBackground(const Rect &r)
{
	if (!IsMainView3D()) {
		GfxFillRect(r, PC_BLACK);
		return;
	}

	const DrawPixelInfo *dpi = _cur_dpi;
	int left = std::max(r.left, dpi->left), right = std::min(r.right, dpi->left + dpi->width - 1);
	int top = std::max(r.top, dpi->top), bottom = std::min(r.bottom, dpi->top + dpi->height - 1);
	if (left > right || top > bottom) return;
	ClearForView3D(left, top, right + 1, bottom + 1);
}

/**
 * The shapes of the icons on a grid of 24 by 24: lines through points, separated by semicolons. A shape "o x,y r" is a circle.
 */
static constexpr std::string_view _touch_icon_shapes[] = {
	"5,20 13,12;11,6 18,13;9,8 13,4 20,11 16,15 9,8", // Build
	"6,4 18,4 19,6 19,16 17,18 7,18 5,16 5,6 6,4;5,11 19,11;8,18 6,21;16,18 18,21;o 9,14.5 0.6;o 15,14.5 0.6", // Train
	"8,3 5,21;16,3 19,21;7.3,7 16.7,7;6.6,12 17.4,12;5.8,17 18.2,17", // Tracks
	"9,17 9,15 7,12.5 6,10 6.6,7 8.6,4.8 12,4 15.4,4.8 17.4,7 18,10 17,12.5 15,15 15,17 9,17;10,20.5 14,20.5", // Tips
	"4,7 20,7;4,12 20,12;4,17 20,17", // More
	"8,5 8,19;16,5 16,19", // Pause
	"7,4 19,12 7,20 7,4", // Play
	"4,5 12,12 4,19;12,5 20,12 12,19", // Fast
	"3,6 9,4 15,6 21,4 21,18 15,20 9,18 3,20 3,6;9,4 9,18;15,6 15,20", // Map
	"7,3 4,21;17,3 20,21;12,4 12,7;12,10.5 12,13.5;12,17 12,20", // Road
	"4,5 20,5 20,17 4,17 4,5;4,11 20,11;12,5 12,11;o 8,18.5 1.8;o 16,18.5 1.8", // Bus
	"3,14 21,14 18,20 6,20 3,14;7,14 7,9 17,9 17,14;12,9 12,4", // Ship
	"12,3 10.5,5 10.5,9.5 3,14 3,16 10.5,13.7 10.5,18.5 8,20.5 8,21.5 12,20.5 16,21.5 16,20.5 13.5,18.5 13.5,13.7 21,16 21,14 13.5,9.5 13.5,5 12,3", // Plane
	"3,9 12,4 21,9 3,9;6,9 6,17;18,9 18,17;3,17 21,17;5,21 19,21", // Station
	"12,3 6,10 9,10 5,16 19,16 15,10 18,10 12,3;12,16 12,21", // Tree
	"3,12 12,4 21,12;6,10 6,20 18,20 18,10;10,20 10,14 14,14 14,20", // House
	"3,20 3,10 9,14 9,10 15,14 15,4 19,4 21,20 3,20", // Factory
	"o 12,12 8.5;15,8.6 13,7.6 10.5,7.9 9.4,9.6 10.4,11.4 13.8,12.4 14.7,14.4 13.4,16.2 10.8,16.4 9,15.4;12,6 12,7.6;12,16.4 12,18", // Coins
	"4,4 16,4 20,8 20,20 4,20 4,4;8,4 8,9 15,9 15,4;7,20 7,14 17,14 17,20", // Save
	"o 12,12 3.2;o 12,12 6.6;12,2.6 12,5.4;12,18.6 12,21.4;2.6,12 5.4,12;18.6,12 21.4,12;5.4,5.4 7.3,7.3;16.7,16.7 18.6,18.6;5.4,18.6 7.3,16.7;16.7,7.3 18.6,5.4", // Settings
	"4,4 4,20 20,20;7,15 11,10 14,13 20,6", // Graph
	"7,4 17,4 16.5,11 14,14 10,14 7.5,11 7,4;7,6 3.5,6 4.5,10 7.5,11;17,6 20.5,6 19.5,10 16.5,11;12,14 12,19;8,20 16,20", // Trophy
	"5,21 5,4 18,4 15,8.5 18,13 5,13", // Flag
	"12,6 9,4.5 3,4.5 3,18.5 9,18.5 12,20 15,18.5 21,18.5 21,4.5 15,4.5 12,6 12,20", // Book
	"3,6 21,6 21,18 3,18 3,6 12,13 21,6", // Mail
	"9,18 9,5 19,3 19,16;o 6.5,18 2.5;o 16.5,16 2.5", // Music
	"o 12,12 9;12,11 12,16.5;12,7.4 12,7.6", // Info
	"6,18 18,6;o 7.5,7.5 2.5;o 16.5,16.5 2.5", // Percent
	"5,21 5,3 15,3 15,21;15,9 20,9 20,21;3,21 21,21;8.5,7 11.5,7;8.5,11 11.5,11;8.5,15 11.5,15", // Company
	"o 10.5,10.5 6.5;15.5,15.5 21,21;10.5,7.5 10.5,13.5;7.5,10.5 13.5,10.5", // ZoomIn
	"o 10.5,10.5 6.5;15.5,15.5 21,21;7.5,10.5 13.5,10.5", // ZoomOut
	"11,5 4,12 11,19;4,12 20,12", // Back
	"4,13 9.5,18.5 20,6", // Check
	"5,14 12,7 19,14;12,7 12,19", // Ctrl
	"6,7 18,7 19,18 5,18 6,7;5.6,12.5 18.4,12.5;9,3 15,3;12,3 12,7;8,18 7,21;16,18 17,21", // Tram
	"12,21 12,13;5,4 17,4 20,8.5 17,13 5,13 5,4", // Sign
	"o 12,12 9;12,5.5 15,12 12,18.5 9,12 12,5.5;9,12 15,12", // Compass
	"6,6 18,18;18,6 6,18", // Cancel
};
static_assert(std::size(_touch_icon_shapes) == to_underlying(TouchIcon::End));

/**
 * Get the shape of an icon.
 * @param icon The icon.
 * @return Lines through points on a grid of 24 by 24.
 */
std::string_view GetTouchIconShape(TouchIcon icon)
{
	return _touch_icon_shapes[to_underlying(icon)];
}

/** A line with round ends, or a circle. */
struct IconStroke {
	float x0, y0, x1, y1;
	float radius; ///< Radius of the circle around the first point, or negative for a line.

	/** Distance of a point to the middle of the stroke. */
	float Distance(float x, float y) const
	{
		if (this->radius >= 0) return std::abs(std::hypot(x - this->x0, y - this->y0) - this->radius);
		float dx = this->x1 - this->x0, dy = this->y1 - this->y0;
		float length = dx * dx + dy * dy;
		float t = length == 0 ? 0 : Clamp(((x - this->x0) * dx + (y - this->y0) * dy) / length, 0.0f, 1.0f);
		return std::hypot(x - this->x0 - t * dx, y - this->y0 - t * dy);
	}
};

/** Read a number, and the comma or space after it. */
static float ReadNumber(std::string_view &text)
{
	float value = 0, unit = 1;
	bool fraction = false;
	while (!text.empty() && (text.front() == '.' || (text.front() >= '0' && text.front() <= '9'))) {
		if (text.front() == '.') {
			fraction = true;
		} else if (fraction) {
			unit /= 10;
			value += (text.front() - '0') * unit;
		} else {
			value = value * 10 + (text.front() - '0');
		}
		text.remove_prefix(1);
	}
	if (!text.empty() && (text.front() == ',' || text.front() == ' ')) text.remove_prefix(1);
	return value;
}

/** Get the strokes an icon is made of. */
static std::vector<IconStroke> GetIconStrokes(std::string_view shapes)
{
	std::vector<IconStroke> strokes;
	while (!shapes.empty()) {
		std::string_view shape = shapes.substr(0, shapes.find(';'));
		shapes.remove_prefix(std::min(shapes.size(), shape.size() + 1));
		if (shape.starts_with("o ")) {
			shape.remove_prefix(2);
			float x = ReadNumber(shape), y = ReadNumber(shape), radius = ReadNumber(shape);
			strokes.push_back({x, y, x, y, radius});
			continue;
		}
		float x = ReadNumber(shape), y = ReadNumber(shape);
		while (!shape.empty()) {
			size_t before = shape.size();
			float next_x = ReadNumber(shape), next_y = ReadNumber(shape);
			if (shape.size() == before) break;
			strokes.push_back({x, y, next_x, next_y, -1});
			x = next_x;
			y = next_y;
		}
	}
	return strokes;
}

/**
 * Draw an icon in the middle of an area, as large as fits.
 * @param r The area.
 * @param icon The icon.
 * @param colour Its colour.
 */
void DrawTouchIcon(const Rect &r, TouchIcon icon, Colour colour)
{
	int size = std::min(r.Width(), r.Height());
	Rect square{CentreBounds(r.left, r.right, size), CentreBounds(r.top, r.bottom, size), 0, 0};
	square.right = square.left + size - 1;
	square.bottom = square.top + size - 1;

	std::vector<IconStroke> strokes = GetIconStrokes(GetTouchIconShape(icon));
	float unit = size / 24.0f;
	BlendShape(square, colour, [&](int x, int y) {
		float px = (x - square.left + 0.5f) / unit, py = (y - square.top + 0.5f) / unit;
		float distance = 24;
		for (const IconStroke &stroke : strokes) distance = std::min(distance, stroke.Distance(px, py));
		return Clamp((1.0f - distance) * unit + 0.5f, 0.0f, 1.0f);
	});
}
