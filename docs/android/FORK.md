# What this fork adds

This fork of [psyycker/openttd-android](https://github.com/psyycker/openttd-android) makes OpenTTD comfortable to play on a phone.
The rules of the game are those of the OpenTTD release it is based on: everything here is built from the commands the game already
has, with nothing new in savegames or in what is sent to servers.

![The 3D view](screenshots/map.jpg)

## Playing with the fingers

Touching something uses it, instead of moving a cursor. Drag to scroll, use two fingers to zoom, hold to get an explanation.
When building, the plan is shown first with its price, and is only built after confirming. The gestures are listed in
[os/android/README.md](../../os/android/README.md). The trackpad mode of the original app is still there, in the app settings.

## 3D view and phone interface

The map is drawn in 3D with OpenGL ES, and the main menus are large buttons at the bottom of the screen.
The design is described in [the proposal](../superpowers/specs/2026-12-28-3d-view-and-new-interface-design.md).

## Help with building

- **Ready-made layouts**: stations, a junction, a passing loop, a platform beside the line and a depot, which connect to existing track.
- **Report** for each station: the rating and what it is made of.
- **Tips**: what could be improved in the company, only when asked.
- **New train** (in progress): see below.

## New train (in progress)

Suggests complete trains for the track you already have: what to carry, from where to where, which engine and how many wagons,
with the price and the expected profit per year. You can look for the best profit, the lowest price or the fastest trip, change
each part, and buy it with one button. Missing stations and a missing depot along the track are built as well; new lines between
places are not.

How it works:

1. It follows your track, including signals and one-way sections, to find what is connected.
2. It lists the stations on it, and the places beside it where a station would fit.
3. It pairs places that supply a cargo with places that accept it, leaving out cargo that other vehicles already carry.
4. For each pair it tries the engines and wagons on sale, estimates the travel time from power, weight, slopes and curves, and
   from that the yearly profit.
5. Buying gives the ordinary commands one after another, so it needs nothing special from a server.

The estimates have automatic tests. The search, the window and buying have not been tried in real games yet.
See the [design](../superpowers/specs/2026-12-28-new-train-assistant-design.md) and the
[plan](../superpowers/plans/2026-12-28-new-train-assistant.md).

| Part | Source |
|---|---|
| Touch gestures and phone interface | `src/touch_*.cpp` |
| 3D view | `src/view3d*.cpp`, `src/video/view3d_gl.cpp` |
| Ready-made layouts | `src/rail_design*.cpp` |
| Travel time and profit estimates | `src/train_estimate.cpp` |
| Finding trains, buying them, the window | `src/train_planner*.cpp` |

## Bundled computer opponents

`os/android/opponents` has unmodified computer opponents and the libraries they need, from OpenTTD's online content.
Each archive contains its own licence.
