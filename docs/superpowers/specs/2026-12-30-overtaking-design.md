# A second track for overtaking, on a line that is there

Asked for on 2026-12-30, after the experiment in the plan for busy routes. Only regular commands are used, so unmodified servers keep working.

## Where

- *Tips* looks at the way of every train. A piece of line counts when it is one-way, has one-way path signals and no switches, and when the fastest train there
  is at least 1.3 times as fast as the slowest.
- The length is 18 tiles / (1 - slow / fast), at least 40 and at most 80: enough for trains of 5 tiles in the experiment.
- One second track between two stations is enough; then nothing more is suggested there.

## How

- The new switches are directly behind signals of the old track. So its signals stay as they are, and no train waits on a switch for the free way.
- The search for the way is that of *New route*. The new track may touch other track only at its two ends, and may be at most 3 tiles or 1/16 longer than the old one.
- Signals: one for each length of a train, but at least 5 tiles apart, the last one directly before the switch where the tracks meet.
- The switch where the tracks part is built last. Until then no train can get onto the new track, and when something fails all of it is removed.

## Results (2026-12-30)

- 64 games on flat land, 120 and 200 tiles, 4 or 8 trains: fast trains make 27 to 72% more trips, slow ones 0 to 5% fewer. No train got stuck.
- 240 generated maps with hills, towns and rivers, trains of equal speed: 105 second tracks built, each for the price that was shown, no train in trouble, profit
  unchanged. 68 of 68 that were stopped halfway were removed completely.

Not tested: lines of the player with block signals (never suggested), trains that climb much slower than their top speed.
