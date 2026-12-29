# What is wrong here? and Routes: implementation plan

**Goal:** Explain why a train or station is in trouble, with safe buttons; then look at routes stop by stop and adjust automatic ones.
**Specs:** `../specs/2026-12-29-what-is-wrong-design.md`, `../specs/2026-12-29-routes-design.md`.
**Way of working:** in this session, without subagents; nothing is committed until Robert asks.

## Global constraints
- No new commands, savegame data or synchronised settings; only reading the game outside of commands.
- Every button is one regular command that passed the game's own check. Never sell, build, remove, or ignore a signal.

## Review focus
- Train sold, or station removed, while its card is open: the card closes, no crash.
- Two trains facing each other: a circle, not an endless loop.
- Train in a depot, tunnel, on a bridge, or half in a station.
- A healthy line with two trains and one platform: no mark.
- Card and *New route* both draw on the map: opening one closes the other.

## Tasks
- [x] 1. `trouble_chain.{h,cpp}` + `tests/trouble_chain.cpp`: root of a chain of waiting trains, circles.
- [x] 2. `trouble.{h,cpp}`: notes about trains, who is in the way, no way at all, losing money, stations; console `what_is_wrong`.
- [x] 3. Scenarios built by a test AI on the build server; each cause has to be named. 30 maps of *New route* without a mark.
- [x] 4. `trouble_gui.{h,cpp}`: card, coloured way, buttons; button in the train window; marks; *Tips*; setting.
- [x] 5. Try on the emulator; unmodified server.
- [x] 6. Routes: design, then stops one by one, "go straight to", "stop for service"; tests, emulator, server.
