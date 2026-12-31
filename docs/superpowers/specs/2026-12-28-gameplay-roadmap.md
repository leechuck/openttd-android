# Gameplay improvements: order of work (draft, 2026-12-28)

Each step gets its own design before it is built. Everything keeps to the existing commands and savegames,
so public servers keep working. "Decided" is what Robert asked for; "proposed" is Claude's suggestion, still open.

1. **Build a whole route.** Touch two places; get track, stations, depot and a train with price and profit.
   - Decided: choices for shortest, fastest and cheapest, and preferably bars to balance between them.
   - Proposed: three bars; the three choices are buttons that set the bars. The line on the map, the price, the travel
     time and the profit follow the bars. Stations, depot, train and orders reuse the New train helper.
   - Proposed: starts with a single track for one train; passing loops and double track come after that.
2. **Routes.** Look at a route by jumping from stop to stop.
   - Decided: "go straight to ..." and "stop for service" can be added to automatic routes.
   - Proposed: "automatic routes" means those made by the New train helper and by step 1. The helper already makes trains
     skip stations in between; missing are a switch for that, points to pass through, and a service stop.
3. **See the flow.** Colour the 3D map by profit, waiting cargo or busy track.
4. **What is wrong here?** Cause of a stuck or unprofitable train on the map, with a fix where that is safe.
   - Brought forward on 2026-12-29: designed before steps 2 and 3. Approved, see `2026-12-29-what-is-wrong-design.md`. Robert: build this and step 2, in this order.
5. **Undo** the last thing built, at the normal cost of removing it.
6. **Short sessions.** On return: what changed, what needs attention, one next step.
7. **Guided first game.** Done on 2026-12-30, see [design](2026-12-30-first-game-design.md). Decided: a tutorial. Proposed: after 1 to 6, so that it teaches the final way of playing.
8. **Atmosphere.** Day and night, weather, riding along with a train.

9. **Better lines: capacity.** Brought forward by Robert on 2026-12-29, before all steps that are still open; see `2026-12-29-busy-routes-design.md`.
   - Decided: build better stations; double track with proper signals; let a new station extend, join or reuse an
     existing one; reuse existing track.
   - Decided: compute the expected throughput of each piece of track for this, and maybe show it in colour on the map.
   - Proposed: the throughput comes first, as the choice between one track, passing loops and two tracks depends on it.
     Its colours belong to step 3.

Later: extra challenges. The game already has challenges and subsidies.
