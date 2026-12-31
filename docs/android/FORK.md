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
- **First Game** in the main menu explains playing on a small map, step by step. It can be skipped at any point.
- **New route**: touch two places, and get the line, stations, depot and train; see below.
- **Tips** also tells where fast trains are held up by slow ones, and builds a second track there for overtaking.
- **What is wrong?** tells why a train is stuck or loses money, and **Routes** goes through the stops of a train; see below.

## New train

<img src="screenshots/newtrain.jpg" width="300" alt="The list of suggested trains, with cargo, price and yearly profit">

Suggests complete trains for the track you already have: what to carry, from where to where, which engine and how many wagons,
with the price and the expected profit per year. You can look for the best profit, the lowest price or the fastest trip, change
each part, and buy it with one button. Missing stations and a missing depot along the track are built as well. For a new line
between places, use *New route*.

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
| Finding and building a new line | `src/route_search.cpp`, `src/route_planner*.cpp` |
| Choosing its stations | `src/station_picker_gui.cpp` |
| What is wrong with trains and stations | `src/trouble*.cpp` |
| The detailed look | `src/view3d_mesh_detailed.cpp`, `src/video/view3d_gl_detailed.cpp` |
| Guided first game | `src/first_game.cpp`, map in `media/baseset/first_game.dat` |
| Second track for overtaking | `src/overtaking*.cpp` |
| Stops of a train | `src/train_route*.cpp` |

## New route

*New route* (under *Vehicles*) builds a railway where there is none. Touch where to load, then where to deliver. The planned line
appears on the map with its price, travel time and expected yearly profit, and nothing is built before you press *Build*.

- *Shortest*, *Fastest* and *Cheapest* choose the line; three bars set anything in between.
- Drag the line to bend it through a place, up to three times. Drag that pin to move it, touch it to remove it.
- When something gets in the way while building, you choose: find a way around, keep what is built, or remove it.

It builds a single track for one train. It does not build passing loops or double track, or join existing track and stations.

On 30 generated maps it built all 120 lines it was asked for. No train got lost or stuck, 114 lines cost within 5% of the price shown,
and 88 trains earned within 30% of the expected profit; the middle result was 102% of it.

See the [design](../superpowers/specs/2026-12-28-new-route-design.md).

### Stations

*More options*, *Station types* shows pictures of the stations for each end of a line with two tracks: terminus, terminus with bridge, large
terminus, and five drive-through (ro-ro) stations, with a loop, long exits or waiting tracks. Choose the number and length of platforms; the window tells how much space
the station needs, and a station without room there is grey. *Automatic* builds what it always did. The same layouts are in *Ready-made layouts* of the rail tools.
Two giants have twelve platforms: the *Giant terminus* and the *Compact terminus*. A third, the *Giant two-way station*, is only among the ready-made layouts, as
trains reach it from both sides. The ideas are from the [OpenTTD wiki](https://wiki.openttd.org/en/Manual/Railway%20station); the layouts are drawn anew, with path signals.

On generated maps with very productive mines no train got lost, none of the new stations held a train up for more than two months, and the middle profit of each
type was 98% to 105% of what was expected. Large stations often find no room: with four platforms, 40% to 65% of the requests failed for lack of flat land or a way for two tracks.
The giants found room in about one of four requests, and their lines earned 90% to 97% of what was expected; they are for many trains.
See the [design](../superpowers/specs/2026-12-30-station-library-design.md).

## What is wrong here?

A red "!" on the 3D map marks a train that is stuck or loses money, or a station that no vehicle serves. Touch it, or press *What is wrong?* in the
window of a train, to see the reason, the place on the map, and a button for what may help:

- a stopped train in the way: *Start*;
- waiting for a full load that does not come: *Leave now*;
- trains that wait for each other: *Turn around*;
- track that ends, a signal the wrong way round, or track of another type: the place is shown, and you repair it.

It never sells, builds or removes anything. *Tips* lists the same problems. The marks can be switched off in the settings.

Each of 18 made-up problem and control games was judged correctly, and none of the 120 lines above got a wrong mark. The marks are only in the 3D view.
See the [design](../superpowers/specs/2026-12-29-what-is-wrong-design.md).

## The detailed look

*Settings*, *Interface*, *Viewports*, *Look of the map in 3D* is *Simple* at first. *Detailed* has textures, seasons, weather and light, and *Detailed, all effects* adds finer shadows,
soft contours, blur and falling rain and snow. They need more power. Season, time of day and weather can be chosen there too; they change only the picture. Day and night follow
a clock of their own, so that they do not flicker when the game runs fast.

This look is by Michel Dumontier, from [Diorama](https://github.com/micheldumontier/openttd-android) (version 0.1.0-alpha.2), under the same licence, the GPL v2.
The menus, sounds and camera rides of Diorama are not included.

## Overtaking

When trains of clearly different speed (1.3 times or more) share a one-way line, *Tips* says so. Touch the line to see a second track beside the old one,
40 to 80 tiles long, with its price. Trains keep running while it is built, and choose the free track by themselves. This works for lines with a track for
each direction and one-way path signals, like those of *New route*. See the [design](../superpowers/specs/2026-12-30-overtaking-design.md).

## Routes

![The stops of a train, with the way between them coloured](screenshots/route.jpg)

*Routes* (under *Vehicles*) lists all train routes with their trains and profit. Choose one, or press *Route* in the window of a train:

- `<` and `>` move the map from stop to stop, and tell what the train does there and what is waiting.
- *Go here now* sends this train straight to the stop shown. Its orders stay as they are.
- *Go straight*: do not stop at other stations on the way.
- *Service after this*: visit the depot nearest to this stop when service is needed.

The last two change all trains that share the orders; the card says how many. See the [design](../superpowers/specs/2026-12-29-routes-design.md).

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
