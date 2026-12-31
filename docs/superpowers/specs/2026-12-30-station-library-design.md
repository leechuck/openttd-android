# Stations for new routes: design (2026-12-30)

**Why.** *New route* only builds a terminus at both ends of a line with two tracks. The design of 2026-12-29 promised drive-through stations
for three platforms and more, but they were never made.

**Asked for by Robert.** Choose terminus or ro-ro for the ends of a line; make the stations of the
[wiki](https://wiki.openttd.org/en/Manual/Railway%20station) available for more complex ones. Decided: both adjustable layouts and, after
those, the largest of the wiki as fixed copies. Everything else here is Claude's proposal.

**Not in this version.** Stations in the middle of a line, stations for lines with one track, changing a station that is there, tunnels
(they need slopes; bridges do the same on flat land), layouts that only work with block signals.

**It would have failed if** a station from the library makes trains block each other, or a choice silently gives another station.

## What the player sees

*More options* gets a button *Station types*. It opens a window with pictures of all stations, and a button for each end: *Where trains load*
and *Where they unload*. Below the pictures: platforms (- 4 +), what the station is good for, the space it needs, and whether there is room for
it here. Those without room are grey. A choice makes a line with two tracks, and always a new station at that end.

The same layouts are in *Ready-made layouts* of the rail tools, for building by hand.

## Adjustable layouts

| Layout | From the wiki | Platforms |
|---|---|---|
| Terminus | Terminus | 1 to 8 |
| Terminus with bridge | Ro-Ro terminus, 2 bays: leaving and arriving trains never meet | 2 |
| Large terminus | Light advanced 10 bay station: pairs of platforms, exits on bridges over the entrance | 4, 6, 8 |
| Ro-ro | Ro-Ro | 1 to 8 |
| Ro-ro, busy | Long entrance; a place to wait before and after | 1 to 8 |
| Ro-ro with long exits | Long exits | 1 to 8 |
| Ro-ro with waiting tracks | Waiting bay | 1 to 8 |
| Ro-ro with loop | Ro-Ro with the way back built in, so it fits where a terminus does | 1 to 8 |

The layouts are drawn anew from their description, with path signals; nothing is copied from the wiki, whose text and pictures are under the GFDL.

Step one, these layouts, was made and tested on 2026-12-30.

## Large copies (second step, made on 2026-12-30)

All have twelve platforms, the default limit of the game for the size of a station. The length of the platforms can be chosen.

| Layout | From the wiki | What is different |
|---|---|---|
| Giant two-way station | High throughput ro-ro station | bridges instead of tunnels, path signals. Four ports, so only for building by hand |
| Giant terminus | one end of the same | the other end is left out |
| Compact terminus | Compact terminus | one track in and one out, which split in two; no depots behind the platforms |

Left out: the advanced combined station, as its lines go through tunnels below the platforms, which is not possible on flat land; and the
"epic" terminus, which is wider than twelve platforms and only partly visible in its picture.

New lines ask for both stations before anything else, the one with fewer trees first: a town that saw a forest cleared for the first
station refused the second one.

## How it works

A station is a layout with one way in and one way out; the search for the two tracks does not care on which side they are. So a ro-ro needs
no new search. Layouts can have bridges now. *Automatic* stays with a terminus unless tests show that a ro-ro earns more.

## How we know it works

- Unit tests for each layout, size and rotation: tracks connect, each platform is reached and left, no 90 degree turns.
- 60 generated maps for each layout, two years: no train lost or stuck, price within 5%, everything is removed after an abort.
- An unmodified server; the choice, the preview and the building on the emulator, upright and sideways.
