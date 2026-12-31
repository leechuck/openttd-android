# New route for many trains: plan

**Goal:** *New route* builds lines for several trains. **Spec:** `../specs/2026-12-29-busy-routes-design.md`.

**Rules:** only regular commands; no new savegame data or synchronised settings; one-track plans stay exactly as they are; never change or remove
track of the player without it being shown on the card. No commits unless Robert asks.

- [x] 1. Search: tiles that are taken (by the first track), a mild preference for tiles beside it. Unit tests: parallel on flat land, parts around an
      obstacle, parts when one side is cheaper, never touches the first track.
- [x] 2. Two tracks: station heads with a crossover, second search, signals, train count, price, building, removing. Console first.
- [x] 3. 30 maps with the promised number of trains, two years, `what_is_wrong` silent.
- [x] 4. Card: *Trains* and *Track*; line on the map. Emulator, upright and sideways. Unmodified server.
- [x] 5. Passing places, *Automatic*, how many trains fit. Same checks.
  Results (2026-12-29): with several trains wanted on one track, 251 of 594 lines between industries got passing places and 2 to 4 trains;
  the others have no room for them or are too short. All prices were within 4%. Profits: median 1.06 to 1.17 of the promise, but only about 45%
  are within 30% (as with a single train on one track; the target of 75% is not reached), 18 to 29% are lower than that. *Automatic* takes one track for one
  train, else passing places or two tracks; where the line can use old track, two tracks on that are preferred according to *Reuse*. New lines
  never connect to a line with passing places. In the last round 1,362 lines with several trains: none at a standstill. Online on an unmodified server: three
  lines with passing places, each shared by two trains. The build with assertions is clean. The card was looked at upright and sideways;
  a line with passing places was not built with the finger, for lack of money in the test game.
  Also fixed, and in the version on the phone: several lines with two tracks at one station could block each other for good (8 of 188 lines
  between towns at full *Reuse*). A line no longer comes in along the way out of its station, and old round trips are filled to 75% at most.
  Known gaps: about 1 in 700 trains stays in its depot, because others always take the platform first. Where no line is possible a search can take long.
- [x] 6. *Reuse* bar, junctions, joining stations, level crossings. Same checks, and the old line keeps its trains and profit.
- [x] 6b. *Room* bar (asked for on 2026-12-29): keep land free beside platforms for up to four more; line and depot stay out of it.
  Results for 6 and 6b (new maps, two years or more each): 1135 lines, 281 of them on shared track: no collisions, none gone, all trains started;
  4 trains lost their way for 2 or 3 months of 35. With *Reuse* at full 84 of 202 town lines share track instead of 53 of 194 in the middle, for about
  7% less yearly profit of all trains. *Room* in the middle: at least two free rows beside 97% of the stations at industries, 84-86% in towns.
  Lines that fail halfway are removed completely, also from shared track (179 of 179). Works on an unmodified server (not tried there with shared track).
  Found on the way: removing a signal while a train waits at it lets that train drive on, into another one. Old signals are now only
  removed by the timer for waiting trains, when no train or reserved way is there. A crashed train has no direction, so never follow its reservation.
- [x] 6c. A new line uses the station and platforms that are there, also where trains load; new platforms beside them only when waiting
  trains take all of them (reported on 2026-12-29).
  Results: on the savegame from the phone all 16 single lines to or from a used station share it (24 cases, 16 chains of three lines, no
  collision). Random maps: about 900 lines, none gone, 320 of 320 fine in the check for trains that block each other, 60 of 60 repeats
  without a collision, unfinished second lines taken away again without harm to the first in all cases. The build with assertions is
  clean. On the emulator it was built with the finger, upright; the card was looked at sideways too. Known gaps: with *Two tracks*, a line
  that is nearly all on old track may get no stop for service; its trains then look for a depot on their own and can get lost (28 of
  24,620 train-months in the busiest test, 0 to 8 of about 10,000 in the others). At full *Reuse*, a third line can still get a separate station.
  Online on an unmodified server: a second line on the track of the first (76 of 78 tiles), both trains run. On the phone since 2026-12-29, 17:09.
- [x] 6d. *More options* panel (asked for on 2026-12-29, see the design): distance between signals, platforms, stations, crossings, depot. It
  takes the place of the bars, so the card is only one row higher. With the defaults 24 lines on the savegame are the same as before, and all
  66 combinations with an option were built and run. 531 lines on random maps with unusual options: none gone, none left half-built. Also
  fixed: a bridge of the way back could end on new track that both directions use, so building stopped halfway (seen once; the version on the
  phone has this too). Long searches say that they still look. Not there: length of platforms, kinds of signals, crossings only on the level.
  Online on an unmodified server: passed.
- [x] 7. Experiment with overtaking (2026-12-30). Overtaking and three tracks are left out of *New route*, because a new line has trains of one kind only.
  Setup: flat land, a circuit with a station of four platforms at each end, 60, 120 or 200 tiles apart, trains of 5 tiles, a second lane in each
  direction. 1,200 games with trains of two speeds, 288 with breakdowns or lanes given by the orders, 64 with up to 40 trains. Trips were counted.
  - Trains of different speed: a second lane helps when it is long enough. With 64 and 128 km/h, 40 tiles give the fast trains 30 to 70% more
    trips, 10 or 20 tiles nothing. With 112 and 160 km/h it takes 60 tiles for 24 to 44%. Slow trains lose 0 to 9% there. No train got stuck.
  - Path signals are as good as block signals from 40 tiles on. Lanes given by waypoints in the orders are worse than letting the trains choose.
  - Trains of the same speed: no gain, also not with breakdowns (reduced or normal).
  - Three tracks: a second lane along the whole way never let more trains of the same speed through. The stations with four platforms are full first.
  - How often it would matter: in the two tests with the most reuse, 14 of 520 lines share enough track with trains of a clearly different speed
    (estimated from the monthly positions and speeds of the trains). There, the old line would need the second lane, not the new one.
  Not tested: hills, loading times, mixed lengths of trains.

**Most likely to go wrong:** a station without room for the head; the second track is shut in by the first; a train longer than the gap after a
junction; money running out half way; the mine produces less than expected.

## Results of tasks 1-4 (2026-12-29)

- 30 maps, 120 pairs of industries, two tracks: 113 lines built (5 without flat land for the stations, 2 without a way), no train lost, 105 prices within
  5%, 97 profits within 30%, median 1.01. The number of trains is the most profitable one: usually 1, because industries on these maps produce little.
- As many trains as fit (up to 10, up to 4 platforms): 112 lines, every train kept going between its stations for two years.
- Towns: 95 lines, profits as exact as with one track (median 0.84 for both).
- A failure after any step: 125 of 125 lines removed completely. Once the first train runs, the line stays.
- One track: the same results as before.
- With very high production (a test script raises it), 112 lines with 1-8 trains: 109 profits within 30%, median 0.98. The 34 lines with as many trains as
  fit: median 0.97. So the room for trains on the card is right.
