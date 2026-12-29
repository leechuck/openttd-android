/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

/** @file touch_gesture.cpp Tests for the recognition of touch gestures. */

#include "../stdafx.h"

#include "../3rdparty/catch2/catch.hpp"
#include "../3rdparty/fmt/format.h"

#include "../touch_gesture.h"

#include "../safeguards.h"

/** Records the actions as text. */
class RecordingHost : public TouchHost {
public:
	TouchTarget target = TouchTarget::Map;
	std::vector<std::string> log;
	float pan_x = 0, pan_y = 0, list_y = 0;

	void Add(std::string_view name, float x, float y) { this->log.push_back(fmt::format("{} {:.0f},{:.0f}", name, x, y)); }

	TouchTarget Classify(float, float) override { return this->target; }
	void Tap(float x, float y) override { this->Add("tap", x, y); }
	void Hover(float x, float y) override { this->Add("hover", x, y); }
	void Press(float x, float y) override { this->Add("press", x, y); }
	void Drag(float x, float y) override { this->Add("drag", x, y); }
	void Release() override { this->log.emplace_back("release"); }
	void CancelPress() override { this->log.emplace_back("cancel"); }
	void GrabWindow(float x, float y) override { this->Add("window", x, y); }
	void LongPress(float x, float y) override { this->Add("hold", x, y); }
	void EndLongPress() override { this->log.emplace_back("endhold"); }
	void StartAiming(float x, float y) override { this->Add("aim", x, y); }
	void GrabHandle(float x, float y) override { this->Add("grab", x, y); }
	void MoveHandle(float x, float y) override { this->Add("move", x, y); }
	void DropHandle(bool keep) override { this->log.emplace_back(keep ? "drop" : "back"); }
	void BeginPan(float x, float y) override { this->Add("pan", x, y); }
	void Pan(float dx, float dy) override { this->pan_x += dx; this->pan_y += dy; }
	void BeginListScroll(float x, float y) override { this->Add("list", x, y); }
	void ListScroll(float dy) override { this->list_y += dy; }
	void Zoom(bool in, float x, float y) override { this->Add(in ? "in" : "out", x, y); }
};

using Log = std::vector<std::string>;

TEST_CASE("Touch - tap clicks where the finger is")
{
	RecordingHost host;
	TouchGestures touch(host);
	touch.Down(1, 100, 100, 0);
	touch.Move(1, 103, 102, 20);
	touch.Up(1, 80);
	CHECK(host.log == Log{"tap 100,100"});
	CHECK_FALSE(touch.IsActive());
}

TEST_CASE("Touch - double tap hits the same spot")
{
	RecordingHost host;
	host.target = TouchTarget::List;
	TouchGestures touch(host);
	touch.Down(1, 100, 100, 0);
	touch.Up(1, 50);
	touch.Down(1, 112, 95, 200);
	touch.Up(1, 250);
	touch.Down(1, 112, 95, 2000);
	touch.Up(1, 2050);
	CHECK(host.log == Log{"tap 100,100", "tap 100,100", "tap 112,95"});
}

TEST_CASE("Touch - dragging the map scrolls, and never clicks")
{
	RecordingHost host;
	TouchGestures touch(host);
	touch.Down(1, 100, 100, 0);
	touch.Move(1, 120, 100, 16);
	touch.Move(1, 150, 110, 32);
	touch.Move(1, 150, 111, 500);
	touch.Up(1, 900);
	touch.Tick(916);
	CHECK(host.log == Log{"pan 100,100"});
	CHECK(host.pan_x == 30);
	CHECK(host.pan_y == 11);
}

TEST_CASE("Touch - a flick continues and comes to rest, and a touch stops it")
{
	RecordingHost host;
	TouchGestures touch(host);
	uint32_t now = 0;
	auto flick = [&]() {
		touch.Down(1, 0, 0, now);
		for (int i = 1; i <= 10; i++) touch.Move(1, i * 20.0f, 0, now += 10);
		touch.Up(1, now += 5);
	};

	flick();
	float lifted = host.pan_x;
	for (int i = 0; i < 300; i++) touch.Tick(now += 16);
	float rest = host.pan_x;
	CHECK(rest > lifted + 50);
	CHECK(rest < lifted + 2000);
	touch.Tick(now += 16);
	CHECK(host.pan_x == rest);

	flick();
	touch.Tick(now += 16);
	touch.Down(1, 0, 0, now);
	float stopped = host.pan_x;
	touch.Tick(now += 16);
	CHECK(host.pan_x == stopped);
}

TEST_CASE("Touch - drawing starts where the finger was put down")
{
	RecordingHost host;
	host.target = TouchTarget::DrawTool;
	TouchGestures touch(host);
	touch.Down(1, 100, 100, 0);
	touch.Move(1, 140, 100, 16);
	touch.Move(1, 180, 100, 32);
	touch.Up(1, 48);
	CHECK(host.log == Log{"hover 100,100", "press 100,100", "drag 140,100", "drag 180,100", "release"});
}

TEST_CASE("Touch - a second finger cancels drawing and scrolls instead")
{
	RecordingHost host;
	host.target = TouchTarget::DrawTool;
	TouchGestures touch(host);
	touch.Down(1, 100, 100, 0);
	touch.Move(1, 140, 100, 16);
	touch.Down(2, 240, 100, 32);
	touch.Move(1, 140, 120, 48);
	touch.Move(2, 240, 120, 48);
	touch.Up(2, 64);
	touch.Move(1, 140, 130, 80);
	touch.Up(1, 400);
	CHECK(host.log == Log{"hover 100,100", "press 100,100", "drag 140,100", "cancel", "pan 190,100"});
	CHECK(host.pan_y == 30);
}

TEST_CASE("Touch - two fingers on the map never build, also when put down one after the other")
{
	RecordingHost host;
	host.target = GENERATE(TouchTarget::DrawTool, TouchTarget::PointTool);
	TouchGestures touch(host);
	touch.Down(1, 100, 100, 0);
	touch.Down(2, 200, 100, 30);
	touch.Up(1, 60);
	touch.Up(2, 70);
	CHECK(host.log == Log{"hover 100,100", "pan 150,100"});
}

TEST_CASE("Touch - placing a single thing happens where the finger is lifted")
{
	RecordingHost host;
	host.target = TouchTarget::PointTool;
	TouchGestures touch(host);
	touch.Down(1, 100, 100, 0);
	touch.Move(1, 140, 100, 16);
	touch.Up(1, 32);
	CHECK(host.log == Log{"hover 100,100", "hover 140,100", "tap 140,100"});
}

TEST_CASE("Touch - something on the map is moved with one finger, and put back by a second one")
{
	RecordingHost host;
	host.target = TouchTarget::Handle;
	TouchGestures touch(host);
	touch.Down(1, 100, 100, 0);
	touch.Up(1, 50);
	CHECK(host.log == Log{"tap 100,100"});

	host.log.clear();
	touch.Down(1, 100, 100, 1000);
	touch.Move(1, 140, 100, 1016);
	touch.Move(1, 150, 110, 1032);
	touch.Up(1, 1048);
	CHECK(host.log == Log{"grab 100,100", "move 140,100", "move 150,110", "drop"});

	host.log.clear();
	touch.Down(1, 100, 100, 2000);
	touch.Move(1, 140, 100, 2016);
	touch.Down(2, 200, 100, 2032);
	touch.Up(1, 2048);
	touch.Up(2, 2064);
	CHECK(host.log == Log{"grab 100,100", "move 140,100", "back", "pan 170,100"});
}

TEST_CASE("Touch - holding still with a tool allows to aim first")
{
	RecordingHost host;
	host.target = TouchTarget::DrawTool;
	TouchGestures touch(host);
	touch.Down(1, 100, 100, 0);
	touch.Tick(TouchGestures::LONG_PRESS - 1);
	CHECK(host.log == Log{"hover 100,100"});
	touch.Tick(TouchGestures::LONG_PRESS);
	touch.Move(1, 140, 100, 600);
	touch.Up(1, 700);
	CHECK(host.log == Log{"hover 100,100", "aim 100,100", "hover 140,100", "tap 140,100"});
}

TEST_CASE("Touch - holding explains, holding and dragging picks up")
{
	RecordingHost host;
	host.target = TouchTarget::List;
	TouchGestures touch(host);
	touch.Down(1, 100, 100, 0);
	touch.Tick(500);
	touch.Up(1, 900);
	CHECK(host.log == Log{"hold 100,100", "endhold"});

	host.log.clear();
	touch.Down(1, 100, 100, 1000);
	touch.Tick(1500);
	touch.Move(1, 100, 160, 1600);
	touch.Up(1, 1700);
	CHECK(host.log == Log{"hold 100,100", "endhold", "press 100,100", "drag 100,160", "release"});
}

TEST_CASE("Touch - lists scroll, scrollbars follow at once, windows move")
{
	RecordingHost host;
	TouchGestures touch(host);

	host.target = TouchTarget::List;
	touch.Down(1, 100, 100, 0);
	touch.Move(1, 100, 80, 16);
	touch.Move(1, 100, 50, 32);
	touch.Up(1, 500);
	CHECK(host.log == Log{"list 100,100"});
	CHECK(host.list_y == -30);

	host.log.clear();
	host.target = TouchTarget::Grab;
	touch.Down(1, 10, 10, 1000);
	touch.Move(1, 10, 12, 1016);
	touch.Up(1, 1032);
	CHECK(host.log == Log{"press 10,10", "drag 10,12", "release"});

	host.log.clear();
	host.target = TouchTarget::Window;
	touch.Down(1, 10, 10, 2000);
	touch.Move(1, 40, 10, 2016);
	touch.Up(1, 2032);
	CHECK(host.log == Log{"window 10,10", "drag 40,10", "release"});
}

TEST_CASE("Touch - pinching zooms around the fingers")
{
	RecordingHost host;
	TouchGestures touch(host);
	touch.Down(1, 100, 100, 0);
	touch.Down(2, 200, 100, 10);
	touch.Move(2, 300, 100, 20);
	touch.Move(2, 180, 100, 30);
	CHECK(host.log == Log{"pan 150,100", "in 200,100", "out 140,100"});
}

TEST_CASE("Touch - distances scale with the density of the screen")
{
	RecordingHost host;
	TouchGestures touch(host);
	touch.SetDensity(3);
	touch.Down(1, 100, 100, 0);
	touch.Move(1, 120, 100, 16);
	touch.Up(1, 50);
	CHECK(host.log == Log{"tap 100,100"});
}

TEST_CASE("Touch - cancelling, e.g. for a phone call, does not build")
{
	RecordingHost host;
	host.target = TouchTarget::DrawTool;
	TouchGestures touch(host);
	touch.Down(1, 100, 100, 0);
	touch.Move(1, 140, 100, 16);
	touch.Cancel();
	touch.Up(1, 32);
	CHECK(host.log == Log{"hover 100,100", "press 100,100", "drag 140,100", "cancel"});
}

/** A map that can be turned. */
class TurningHost : public RecordingHost {
public:
	float scale = 1, angle = 0;

	bool Twist(float scale, float angle, float, float) override
	{
		this->scale *= scale;
		this->angle += angle;
		return true;
	}
};

TEST_CASE("Touch - two fingers zoom and turn a map in 3D continuously")
{
	TurningHost host;
	TouchGestures touch(host);
	touch.Down(1, 100, 300, 0);
	touch.Down(2, 300, 300, 10);
	touch.Move(2, 400, 300, 20);
	CHECK(host.scale == Approx(1.5f));
	CHECK(host.angle == 0);

	/* A slight turn is not on purpose. */
	touch.Move(2, 400, 320, 30);
	CHECK(host.angle == 0);

	touch.Move(2, 400, 400, 40);
	touch.Move(2, 400, 600, 50);
	CHECK(host.angle > 0.3f);
	CHECK(std::ranges::none_of(host.log, [](const std::string &s) { return s.starts_with("in") || s.starts_with("out"); }));
}
