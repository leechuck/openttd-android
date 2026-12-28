# New Train Assistant Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:executing-plans to implement this plan task-by-task (Robert does not want subagents). Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** From "I have track" to "a sensible train is running" in three touches.

**Architecture:** Pure arithmetic (`train_estimate`) is tested without a game. `train_planner` reads the map and makes ranked plans. `train_planner_build` turns
a plan into regular commands, one at a time. `train_planner_gui` shows the list and the card.

**Tech Stack:** C++20, OpenTTD window system, Catch2, CMake/Ninja; Android build with Gradle.

**Spec:** `docs/superpowers/specs/2026-12-28-new-train-assistant-design.md`

**Status, 2026-12-28:** built. Measured on 32 maps: 13 of 19 trains between existing stations and 89 of 124 on bare track were within
30% of the estimate, so the goal of 8 in 10 was missed. The window, tips and buying were tried on an emulator, and buying on a local server.
Not tried: the button in the depot window, copying an identical train, loose wagons in the depot, a failing engine command, the phone held
sideways, and a real phone. The boxes below were not kept up to date.

## Global Constraints

- No new commands, callbacks, savegame data or settings that are synchronised: unmodified servers must accept the app.
- Never remove track, signals or buildings of the player.
- Texts in `src/lang/english.txt` only; OpenTTD coding style (tabs, doxygen comments, `this->`).
- Planning reads the game state only: no `Execute`, no use of `Random()`.
- Starting values: pairs at least 20 tiles apart, 40 pairs examined closely, up to 25% bonus for need in the order only, half of the free room of existing trains is taken.
- The branch has a lot of uncommitted work by Robert: do not commit, stash or reset.

## Review Focus

- The game changes between list and *Buy* (station removed, engine expired, money spent): refuse with a sentence, buy nothing. (Task 5)
- The depot already contains loose wagons or another stopped train: they must not end up in the new train. (Task 5)
- One-way signals let the train go there but not back: no suggestion. (Task 3)
- Company without track, spectator, or no money: the window explains, and does not crash. (Tasks 3, 6)
- A server that answers late, or player leaves the game while buying: the sequence stops cleanly. (Task 5)

---

### Task 1: Estimates (`src/train_estimate.{h,cpp}`, `src/tests/train_estimate.cpp`, both CMakeLists)

**Produces:**
```cpp
struct TrainFigures { uint32_t weight_empty, weight_cargo; uint32_t power; uint32_t max_te; uint16_t max_speed; uint16_t air_drag; uint16_t length; bool maglev; }; // t, t, hp, N, km/h-ish, cached coefficient, 1/16 tile
struct RouteStep { uint8_t length; int8_t climb; uint16_t max_speed; };            // 1/16 tile; +1 up, -1 down; 0 = no limit
std::optional<uint32_t> GetTravelTicks(const TrainFigures &, std::span<const RouteStep>, bool full, uint8_t slope_steepness); // nullopt: stalls
uint GetFreeCargo(uint production, uint transported, uint rating_percent, uint room_of_others);     // per month
struct TripFigures { uint32_t ticks_there, ticks_back, ticks_station; uint capacity; uint cargo_there, cargo_back; Money running_cost, purchase; uint lifetime_years; };
struct TripResult { uint trips_x16; uint load_there, load_back; };                 // per year, average load
TripResult GetTrips(const TripFigures &);
enum class PlanStyle : uint8_t { Profit, Cheapest, Fastest, End };
```
- [ ] Write tests: flat travel at top speed is within 3% of distance/speed; heavier is never faster; a train too weak for the slope gives nullopt; `GetFreeCargo(100, 0, 60, 0) == 60`, `(100, 60, 60, 0) == 0`, `(100, 0, 60, 40) == 40` (half of the room); a trip never loads more than its capacity, nor more in a year than there is.
- [ ] See them fail to compile, implement with the formula of `GroundVehicle::GetAcceleration`, see them pass.

### Task 2: Siding with a platform (`src/rail_design.{h,cpp}`, `src/tests/rail_design.cpp`)

**Produces:** `RailDesignType::SidePlatform` before `End`: the line at row 0 and one platform of `length` at row 1, 2 ports; path signals at both sides of platform and line, so either can be used in both directions.
- [ ] Extend the expected number of ports and the platform tests; add "a train can pass while the platform is occupied" and "platform reachable from both sides, and leaves to both".
- [ ] Fail, implement, pass. It is also offered in the window for layouts.

### Task 3: Networks, places and pairs (`src/train_planner.{h,cpp}`)

**Produces:**
```cpp
struct PlannedStop { StationID station; TileIndex tile; Axis axis; uint8_t length; enum class Kind { Existing, LineEnd, Siding, OnLine } kind; RailDesignSpec design; Money cost; };
struct PlannedDepot { TileIndex tile; DiagDirection dir; bool existing; Money cost; };
struct TrainPlan { CargoType cargo; bool both_ways; PlannedStop from, to; PlannedDepot depot; EngineID engine, wagon; uint8_t wagons; RailType railtype; Money price, profit; uint amount, distance; uint32_t ticks; bool full_load; int64_t order_value; };
class TrainPlanner { void Start(PlanStyle, TileIndex track = INVALID_TILE); bool Step(std::chrono::microseconds); std::span<const TrainPlan> GetPlans() const; StringID GetProblem() const;
	std::vector<TrainPlan> GetAlternatives(const TrainPlan &, PlanPart) const; bool Recalculate(TrainPlan &) const; };
```
- [ ] Follow track with `CFollowTrackRail`/`No90` over (tile, trackdir), refuse one-way signals from behind; Dijkstra from stop A to stop B and back gives the `RouteStep`s. Trains can turn around in stations.
- [ ] Need and estimate as in the spec; engine and wagon figures through test runs of `Commands::BuildVehicle`.
- [ ] Console command `plan_trains [style]` (developer only) prints the plans; used by the game tests.
- [ ] Check on a prepared map: two unconnected lines never give a plan between them; one-way line without return gives none; no company or no track gives a problem text.

### Task 4: New stops and depots (`src/train_planner.cpp`)

- [ ] Candidates at line ends, sidings and (unused lines only) on the line; nothing where signals, slopes or buildings are in the way. Prices by `CheckRailDesign` and test commands.
- [ ] A new depot next to straight flat track that can reach the route, nearest the loading place.
- [ ] Same prepared map: a mine beside bare track gets a stop; the track of the player is unchanged afterwards except for what the plan lists.

### Task 5: Buying (`src/train_planner_build.{h,cpp}`, `rail_design_build.cpp`, `vehicle_gui.cpp`, `train_gui.cpp`)

**Produces:** `void BuyPlannedTrain(const TrainPlan &); bool IsBuyingTrain(); bool TrainPlannerBuilt(const CommandCost &, VehicleID)` (the last is called first by `CcBuildPrimaryVehicle` and `CcBuildWagon`; true means handled).
- [ ] Recalculate first; refuse if the price rose or something is gone.
- [ ] States: Stops, Depot, Engine, Wagons, Orders, Start; each waits for the visible result, at most 15 seconds; `use_free_vehicles = false`; stop on company or game change.
- [ ] On failure sell the unfinished train only, and report one sentence.
- [ ] Copy (`CloneVehicle`, shared orders) when the same route has a train of the same engine and length.
- [ ] Check in the game: alone, on a local server, with loose wagons in the depot, and with an engine command made to fail.

### Task 6: List and card (`src/train_planner_gui.{h,cpp}`, `widgets/train_planner_widget.h`, `touch_dock.cpp`, `depot_gui.cpp`, `advisor_gui.cpp`, `english.txt`)

- [ ] `ShowTrainPlanner(TileIndex track = INVALID_TILE)`: styles, list, progress, problem text; card with change, - and +, Cancel, Buy; choosing track on the map; route shown on the map.
- [ ] First tile of *Trains*; button in the depot window; tips about an industry near own track open it.
- [ ] Screenshots upright and sideways, on the desktop and on the emulator.

### Task 7: Does it keep its promises?

- [ ] Script: fixed map, buy the first plan of each style on 10 routes, two years at full speed; compare profit. At least 8 of 10 within 30%, none lost, none blocking.
- [ ] All unit tests; list within one second on 256x256 with 50 trains; phone build installs and starts.
