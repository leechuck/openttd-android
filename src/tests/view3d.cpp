/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

/** @file view3d.cpp Tests of the camera of the 3D view. */

#include "../stdafx.h"

#include "../3rdparty/catch2/catch.hpp"

#include "../view3d.h"

#include "../safeguards.h"

static Camera3D MakeCamera(int width, int height, float distance, float yaw)
{
	Camera3D c;
	c.target = {100, 60, 2};
	c.width = width;
	c.height = height;
	c.distance = distance;
	c.yaw = yaw;
	return c;
}

TEST_CASE("3D camera - directions are those of the 2D view")
{
	Camera3D c = MakeCamera(1080, 2410, 30, 0.7853982f);
	float x, y;
	REQUIRE(c.Project(c.target, x, y));
	CHECK(x == Approx(540).margin(0.1));
	CHECK(y == Approx(1205).margin(0.1));

	/* The x axis goes to the lower left, the y axis to the lower right, and up is up. */
	float px, py;
	REQUIRE(c.Project(c.target + Vec3{2, 0, 0}, px, py));
	CHECK(px < x);
	CHECK(py > y);
	REQUIRE(c.Project(c.target + Vec3{0, 2, 0}, px, py));
	CHECK(px > x);
	CHECK(py > y);
	REQUIRE(c.Project(c.target + Vec3{0, 0, 2}, px, py));
	CHECK(px == Approx(x).margin(0.1));
	CHECK(py < y);
	CHECK_FALSE(c.Project(c.Eye() * 2 - c.target, px, py));
}

TEST_CASE("3D camera - screen and map positions match")
{
	for (auto [w, h] : {std::pair{1080, 2410}, {2410, 1080}}) {
		for (float distance : {Camera3D::MIN_DISTANCE, 34.0f, Camera3D::MAX_DISTANCE}) {
			for (float yaw : {-2.5f, 0.7853982f, 2.0f}) {
				Camera3D c = MakeCamera(w, h, distance, yaw);
				Mat4 m = c.ViewProjection();
				for (auto [sx, sy] : {std::pair{0.1f, 0.1f}, {0.9f, 0.3f}, {0.4f, 0.95f}}) {
					Vec3 p;
					REQUIRE(c.OnPlane(sx * w, sy * h, 2, p));
					float x, y;
					REQUIRE(c.Project(p, x, y));
					CHECK(x == Approx(sx * w).margin(0.5));
					CHECK(y == Approx(sy * h).margin(0.5));
					/* The graphics hardware has to agree. */
					float cw = m[3] * p.x + m[7] * p.y + m[11] * p.z + m[15];
					CHECK(((m[0] * p.x + m[4] * p.y + m[8] * p.z + m[12]) / cw + 1) / 2 == Approx(sx).margin(0.002));
					CHECK((1 - (m[1] * p.x + m[5] * p.y + m[9] * p.z + m[13]) / cw) / 2 == Approx(sy).margin(0.002));
				}
			}
		}
	}
}

TEST_CASE("3D camera - the map stays under the fingers")
{
	Camera3D c = MakeCamera(1080, 2410, 30, 1.2f);
	Vec3 before, after;
	REQUIRE(c.OnPlane(300, 1500, 2, before));
	c.Pan(300, 1500, 450, 1400);
	REQUIRE(c.OnPlane(450, 1400, 2, after));
	CHECK(after.x == Approx(before.x).margin(0.02));
	CHECK(after.y == Approx(before.y).margin(0.02));

	REQUIRE(c.OnPlane(700, 900, 2, before));
	c.Twist(1.4f, 0.5f, 700, 900);
	REQUIRE(c.OnPlane(700, 900, 2, after));
	CHECK(after.x == Approx(before.x).margin(0.02));
	CHECK(after.y == Approx(before.y).margin(0.02));
	CHECK(c.distance == Approx(30 / 1.4f));

	c.Twist(1000, 0, 500, 500);
	CHECK(c.distance == Camera3D::MIN_DISTANCE);
	c.Twist(0.0001f, 0, 500, 500);
	CHECK(c.distance == Camera3D::MAX_DISTANCE);
}

TEST_CASE("3D camera - turning the fingers clockwise turns the map clockwise")
{
	Camera3D c = MakeCamera(1000, 1000, 30, 0.7853982f);
	Vec3 p;
	REQUIRE(c.OnPlane(500, 300, 2, p));
	c.Twist(1, 0.3f, 500, 500);
	float x, y;
	REQUIRE(c.Project(p, x, y));
	CHECK(x > 510);
}
