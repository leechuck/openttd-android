# New train assistant: design (approved 2026-12-28)

**Why.** Getting a train to run takes far too many steps on a phone: find what the track can serve, build stations and a
depot, choose an engine and wagons, set the stops, start. The game knows enough to do all of that from one choice.

**Goal.** From "I have track" to "a sensible train is running" in three touches: *New train*, choose a suggestion, *Buy*.

**Decided by Robert.** The assistant buys trains *and* adds missing stations and depots along existing track.
He asked for: a choice of best / cheapest / similar engine, wagons for a cargo the track can serve, suggested places
to load and to deliver based on need, a proper algorithm, and an interface for it.

**Not a goal.** Laying track between places, landscaping, demolishing anything, managing trains afterwards, road
vehicles, ships and aircraft. No new game rules, savegame data or network commands: public servers must keep working.

**It would have failed if** a suggested train gets lost, blocks a line that worked before, or loses money when the
card promised a profit.

## What the player sees

*Trains* in the dock gets **New train** as its first tile. The window of a depot gets the same button.

    New train                               x
    [Best profit] [Cheapest] [Fastest]
    ------------------------------------------
    Coal   Fenbury Mine -> Tarn Power Station
    140 t/month waiting for a train, 62 tiles
    Engine + 7 wagons                 £ 41,200
    Profit about £ 23,000 a year
    ------------------------------------------
    Passengers   Fenbury <-> Tarnbridge
    Builds a station and a depot      £ 38,900
    Profit about £ 14,000 a year
    ------------------------------------------
    [Choose track on map]        [More choices]

Touching a suggestion moves the map to show the whole route, marks what will be built, and opens a card:

    Coal: Fenbury Mine -> Tarn Power Station
    Engine      Kirby Paul Tank            [change]
    Wagons      7 coal trucks              [ - ] [ + ]
    Load at     Fenbury Woods              [change]
    Deliver to  Tarn Halt  (new station)   [change]
    Total £ 41,200     Profit about £ 23,000 a year
    [Cancel]                                [Buy]

- Every change recalculates price and profit at once. *Change* lists the alternatives, best first, each with its profit.
- *Choose track on map*: touch any piece of track, and only suggestions for that connected track remain.
- When nothing is possible, say why and what would help: no track, track reaches nothing useful, not enough money
  (still listed, in grey, with what is missing).
- Profit is always "about", and suggestions that are expected to lose money are not shown.

## How suggestions are found

Only calculated when the window is opened or a choice changes, spread over several frames so that the game does not stop.

1. **Tracks.** Starting at the stations, depots and track of the company, follow the rails (`CFollowTrackT`: directions,
   one-way signals, tunnels, bridges, no 90 degree turns if the setting forbids them) into connected networks per rail type.
2. **Places to stop.** Existing stations on the network. Then new places: along straight, flat pieces of track, wherever the
   catchment area reaches an industry or enough houses.
3. **Pairs.** For each cargo: places where it is produced x places where it is accepted. A pair stays only when a train
   can go there *and back*, at least 20 tiles apart. Keep the 40 most promising by amount x distance x payment
   and examine only those closely.
4. **Need.** What a new train could really carry each month: production of last month, times the rating a station would get,
   minus what is already transported, by this company or a competitor. Plus part of what waits at the station already.
   Half of the room on trains already running that route is counted as taken. Industries that refuse the cargo now are left out.
   Deliveries to an industry that turns it into something else, and that gets little of it now, get up to 25% extra in the order of the
   list, not in the profit shown. A subsidy counts for the time that is left of it.
5. **Trains.** For each engine that can be bought and has power on all track of the route, with the best wagon for the cargo:
   lengths from one wagon to what the shortest platform holds. Travel time follows from weight, power, tractive effort, slopes
   and speed limits, with the formula the game uses for acceleration; add loading and a turn at each end.
   Reject trains that nearly stop on the steepest slope when full.
6. **Profit per year** = trips x `GetTransportedGoodsIncome(...)` (both directions for passengers and mail), less running
   costs, less purchase price divided by lifetime.

| Style | Means |
|---|---|
| Best profit | highest profit per year (default) |
| Cheapest | lowest total price, including what is built, that still makes a profit |
| Fastest | shortest travel time that still makes a profit |

## What it builds

- **At the end of a line:** a station with one platform there, extending up to the length the train needs.
- **Along a line:** a platform on a siding next to it, so that a loading train does not block the others. This is a new ready-made
  layout made like the passing loop, with the same tests. On one-way track, at the side for its direction.
- **On the line itself** only if no other train uses that track, and the card says so.
- **Depot:** the nearest one that can reach the route; otherwise a new one beside the track, near the loading place.
- Signals, buildings and track of the player are never removed. A place where that would be needed is no candidate.
- Everything is tested with the regular checks first, for the total price, before anything is paid.

## Buying

Build stations and depot, buy the engine, add wagons (converted to the cargo if needed), set the stops, start. The stops: load at A, unload at B,
without stopping at stations between. "Wait until full" at A only for freight on a platform that does not block a line.
If the same route already has such a train, *Buy* makes a copy that shares its stops.

These are the regular commands, one after another, each waiting until the result of the one before is visible. On a server
the existing queue for ready-made layouts is used, made general. Servers refuse callbacks they do not know, so the two
existing ones for new engines and wagons (`CcBuildPrimaryVehicle`, `CcBuildWagon`) also report to the assistant while it is buying.

If a step fails, stop, sell the unfinished train, keep what was built, and say in one sentence what went wrong.

## Approaches considered

1. *One new command that does everything.* Simple and all-or-nothing, but every public server would refuse the app.
2. *Let a computer-player script do it.* Such scripts exist, but they run a company of their own, and not on servers.
3. *Fixed rules* (nearest accepting industry, newest engine). Quick to make, but often wrong, and cannot explain itself.
4. **Chosen: search and estimate inside the app, then give the regular commands.** Works everywhere; the most work, most of
   it in the estimate.

## Code

- `train_planner.*`: networks, places, need, estimate, order. The arithmetic takes plain numbers and is tested without a game.
- `train_planner_build.*`: checks, and the sequence of commands.
- `train_planner_gui.*`: the list and the card, in the look of the phone interface.
- `rail_design.*`: the siding with a platform. `rail_design_build.*`: its queue becomes usable for both.
- `advisor_gui.cpp`: a tip about an unused industry opens the assistant when own track passes it.

## How we know it works

- Unit tests: estimate of need, travel time and profit; the siding, for all directions and lengths.
- In a real game on the desktop build: on a fixed map, buy the first suggestion of each style, run two years, and compare.
  Accept if no train is lost or blocks another, and real profit is within 30% of the estimate for at least 8 of 10 routes.
- On a local server, unmodified and of the same version: the complete purchase, and one with a step that fails.
- The list appears within one second on a 256x256 map with 50 trains, on the phone.

## Order of work

1. Trains between existing stations: algorithm, list, card, buying. Playable by itself.
2. Missing depots and stations, with the siding.
3. Choosing track on the map, copies of existing trains, link from the tips.

## Left to the builder

Exact numbers above (20 tiles, 40 pairs, 25%, half of the room) are starting values, to be tuned with the test game. Texts, icons and spacing.
