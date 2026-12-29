# New route: design (approved 2026-12-28)

**Why.** Laying a line is the most fiddly work on a phone. *New train* helps only where there is track already.

**Goal.** From "that mine, that power station" to a running train: touch two places, adjust if wanted, *Build*.

**Decided by Robert.** Choices for shortest, fastest and cheapest, with bars to balance between them. The app finds the
line, and the player can bend it by dragging it through a point.

Everything below that is not in that paragraph is Claude's proposal.

**Not in this version.** Passing loops, double track, joining existing track or stations, changing the land, road
vehicles, ships, aircraft. No new commands or savegame data: public servers must keep working.

**It would have failed if** it demolishes something of the player, leaves half a line without saying so, promises a
profit that does not come, or feels slow when a bar is moved.

## What the player sees

*New route* is a button in *Build* and in *Trains*. "Touch where to load", then "Touch where to deliver": an industry or a
town. After the first touch, places that accept its cargo are marked. The line then appears on the 3D map, with a card:

    Coal: Fenbury Mine -> Tarn Power Station      x
    [Shortest]  [Fastest]  [Cheapest]
    Short   ----o---------------
    Fast    -----------o--------
    Cheap   -------o------------
    74 tiles, 2 bridges, 1 tunnel       about 31 days
    Engine + 7 coal trucks                   [change]
    Total £ 86,400      Profit about £ 19,000 a year
    [Cancel]                                  [Build]

- The three buttons set one bar to full and the others to nothing. Only the proportion of the bars counts.
  At the start all three are equal.
- **Bending:** drag any part of the line; a pin marks the point, and the line is found again through it. Up to three pins.
  Drag a pin to move it, touch it to remove it. Pins stay when the bars move.
- Where several cargoes are possible, the most profitable is chosen, and touching the title changes it.
- An expected loss is shown in red, but can be built: the player chose these places.
- If no line is possible, say what is in the way: water, a town, buildings, the longest allowed bridge, or money.

## How the line is found

- A* search over tile and direction, for a single track. Each step costs a weighted sum of three things, each scaled
  to a typical flat tile so that the bars are comparable:
  - **short:** tiles;
  - **fast:** estimated time, with extra for curves and climbs, and speed limits of bridges;
  - **cheap:** the price, from the game's own checks (clearing land, foundations, bridges, tunnels).
- Bridges and tunnels are single steps from a suitable slope or bank, within the limits of the game settings.
- Allowed: empty land, trees, fields, level crossings with roads where the game permits them. Crossing any other track is
  only by bridge or tunnel. Never through buildings, stations or property of others. No 90 degree turns.
- Stations: several candidate platforms near each place are start and end points of the same search, so the line and the
  place of the stations are chosen together. One platform at each end, 5 tiles or shorter if there is no room, and a depot
  beside the line near the loading place.
- With pins, one search per section; the direction at a pin has to match on both sides.
- Prices of tiles are remembered while the card is open, so moving a bar repeats only the search. The search works in small
  steps between frames. While a finger is moving, the old line stays, faded, until the new one is ready.
- For the finished line, the exact price comes from the game's checks and the time from the existing travel estimate.
  Engine, wagons and rail type are chosen with the existing profit estimate; *Fast* and *Cheap* also weigh there.

## Building

- Check everything again, with the total price, before the first payment. Keep a reserve of 5% for changes on the way.
- Then the regular commands, in the order: stations, bridges and tunnels, track, depot, train, orders, start. They go
  through the purchase queue that *New train* has, which waits for each result.
- The checks cannot see steps that depend on earlier ones, such as two tracks on one tile, so that price is added by hand,
  as the ready-made layouts do.
- If a step fails (a competitor built there), stop and ask: *Find a way around*, *Keep what is built*, or *Remove it*.
  *Remove* only takes away what this route built. The list needed for that is also the start of *Undo*, a later step.
- A progress line shows how much is done; on a server a long line can take tens of seconds.

## Approaches

1. **Chosen by Robert: the app finds the line, and it can be bent.** Quick, and a poor choice can be corrected.
2. *Bars only.* Simpler, but a valley or town cannot be avoided.
3. *Sketch by finger.* Most control, but more work for every route, and imprecise on a small screen.

For the search: the existing train pathfinder only follows track that exists, so a search of its own is needed. Libraries of
the computer opponents have one, but in their script language, and they cannot be used for the player's company.

## Code

- `route_search.*`: the search, on a small interface for the land, so that it is tested without a game.
- `route_planner.*`: candidates for stations, prices, checks, totals.
- `route_planner_gui.*`: choosing places, card, bars, pins.
- `train_planner.*`: its profit estimate is now tied to routes on existing track; make it accept a line that is not built.
- `train_planner_build.*`: its queue gets the steps for track, bridges and tunnels, and the choices after a failure.
- `view3d_mesh.cpp`: the planned line, with bridges, tunnels and pins.

## How we know it works

- Unit tests of the search: straight, around an obstacle, over a hill, bridge or detour depending on the bars, through a
  pin, no way at all. Each full bar must give a line at least as good in its own measure as the other two.
- On 30 generated maps of different terrain, on the desktop: build 100 routes and run two years. Every train arrives, the price
  is within 5% of the promise, and at least 75% are within 30% of the expected profit.
- On an unmodified local server: a complete route, and one where another company blocks the line half way.
- On the phone, 100 tiles apart: first line within 2 seconds, after moving a bar within half a second. If the
  search is too slow, first look for a coarse line and then refine only near it.

## Order of work

1. The search with tests, and a measurement of its speed on the phone. Stop and reconsider if that fails.
2. Stations, price, train and profit; building from the console on test maps.
3. Choosing places, the card and the bars.
4. Pins, and what happens after a failure.

## Left to the builder

Scaling of the bars, number of candidate platforms, texts, icons and spacing.
