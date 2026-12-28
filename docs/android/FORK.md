# What this fork adds

This fork of [psyycker/openttd-android](https://github.com/psyycker/openttd-android) makes OpenTTD comfortable to play on a phone.
The rules of the game are those of the OpenTTD release it is based on: everything here is built from the commands the game already
has, with nothing new in savegames or in what is sent to servers.

![The 3D view](screenshots/map.jpg)

## Playing with the fingers

Touching something uses it, instead of moving a cursor. Drag to scroll, use two fingers to zoom, hold to get an explanation.
Whatever you build or demolish on the map, by a tap or by dragging, is shown first with its price, and only happens after pressing *Build*. The gestures are listed in
[os/android/README.md](../../os/android/README.md). The trackpad mode of the original app is still there, in the app settings.

## 3D view and phone interface

The map is drawn in 3D with OpenGL ES, and the main menus are large buttons at the bottom of the screen.
The design is described in [the proposal](../superpowers/specs/2026-12-28-3d-view-and-new-interface-design.md).

## Help with building

- **Ready-made layouts**: stations, a junction, a passing loop, a platform beside the line and a depot, which connect to existing track.
- **Report** for each station: the rating and what it is made of.
- **Tips**: what could be improved in the company, only when asked.
- **New train**: suggests and buys complete trains; see below.

## New train

<img src="screenshots/newtrain.jpg" width="300" alt="The list of suggested trains, with cargo, price and yearly profit">

Suggests complete trains for the track you already have: what to carry, from where to where, which engine and how many wagons,
with the price and the expected profit per year. You can look for the best profit, the lowest price or the fastest trip, change
each part, and buy it with one button. Missing stations and a missing depot along the track are built as well; new lines between
places are not.

How it works:

1. It follows your track, including signals and one-way sections, to find what is connected.
2. It lists the stations on it, and the places beside it where a station would fit.
   On a single line it only suggests another train when all trains have a platform at both ends and the signals are path signals;
   otherwise they could end up waiting for each other forever.
3. It pairs places that supply a cargo with places that accept it, leaving out cargo that other vehicles already carry.
4. For each pair it tries the engines and wagons on sale, estimates the travel time from power, weight, slopes and curves, and
   from that the yearly profit.
5. Buying gives the ordinary commands one after another, so it needs nothing special from a server.

It was tried on 32 generated maps (256x256 tiles) where a computer opponent had built the track, each played on for over two years:

| Track | Trains bought | Within 30% of the expected profit | Middle result |
|---|---|---|---|
| With its stations and trains | 19 | 13 | 97% of the expected profit |
| Bare, so with new stations and depots | 116 | 89 | 94% of the expected profit |

None of these trains got lost or jammed. Another 8 on the bare track, for goods and steel, earned nothing, because the test had removed the
trains that supplied those factories. The expected profit is an estimate: what an industry produces changes over the years.

See the [design](../superpowers/specs/2026-12-28-new-train-assistant-design.md) and the
[plan](../superpowers/plans/2026-12-28-new-train-assistant.md).

| Part | Source |
|---|---|
| Touch gestures and phone interface | `src/touch_*.cpp` |
| 3D view | `src/view3d*.cpp`, `src/video/view3d_gl.cpp` |
| Ready-made layouts | `src/rail_design*.cpp` |
| Travel time and profit estimates | `src/train_estimate.cpp` |
| Finding trains, buying them, the window | `src/train_planner*.cpp` |

## Computer opponents

AIAI, AAAHogEx, OpexAI and SimpleAI are included, with the libraries they need, unmodified from OpenTTD's online content.
They are in `os/android/opponents`.

## What is not changed

- The rules of the game, savegames and what is sent to servers are those of OpenTTD 16.0, so games can be moved between this app,
  the original app and the desktop, and public servers for 16.0 can be joined.
- The desktop windows are all still there, and a mouse and keyboard work as before.

## Known limits

- Planting trees in groups and buying vehicles happen without asking first.
- The expected profit of a suggested train is an estimate, see above.
- It was tried on few devices. If the 3D view is slow or wrong, switch it off in the settings ("Show the map in 3D").

## Licences

OpenTTD and the Android port are licensed under the GNU General Public License version 2 ([COPYING.md](../../COPYING.md)), and so is
everything this fork adds. The changes were made in December 2026; the history of this repository shows each of them.

Included parts with their own licence:

| Part | Licence |
|---|---|
| Third-party code in the OpenTTD sources | see [Licensing](../../README.md#30-licensing) in OpenTTD's readme |
| Libraries in the app (SDL, FreeType, ICU, curl, OpenSSL and others) | see [THIRD_PARTY_LICENSES.txt](../../os/android/opponents/openttd/THIRD_PARTY_LICENSES.txt) |
| OpenGFX2 (graphics), OpenMSX (music) | GNU GPL version 2 |
| OpenSFX (sounds) | Creative Commons, or GNU GPL version 2 or later, or CDDL 1.1, depending on the part; see its `license.txt` |
| Computer opponents AIAI, SimpleAI | GNU GPL version 2 |
| Computer opponents AAAHogEx, OpexAI | GNU GPL version 3 |
| Libraries of the computer opponents | GNU GPL version 2; MinchinWeb's MetaLibrary has a permissive licence |

The computer opponents are separate programs that the game runs as scripts. Each archive contains its licence and source code.
