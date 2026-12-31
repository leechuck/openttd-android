# New route for many trains: design (approved 2026-12-29)

**Why.** *New route* builds one track for one train. A good mine needs more, and adding tracks, signals and junctions by hand is
the hardest work in the game on a phone.

**Asked for by Robert.** Routes that are built automatically take several trains. The player chooses between options as in the
wiki: overtaking, two or three tracks, and so on. Crossings are built automatically too. Earlier: better stations, extend or reuse
existing stations and track, compute the throughput, maybe show it in colour. With the approval: a slider for the preference to reuse
existing track; and the tracks of a line need not be parallel everywhere, they may part where that saves money or the land demands it.

Everything else here is Claude's proposal.

**Not in this version.** Changing the land, four or more tracks, junctions of more than two lines at one place (cloverleaf,
roundabout), rebuilding a line that is there already, colours for throughput (step *See the flow*).

**It would have failed if** trains block each other for good, an existing line of the player gets worse without a warning, or the
player has to understand signals.

## What the player sees

The card of *New route* gets two more rows. The rest stays.

    Coal: Fenbury Mine -> Tarn Power Station          x
    [Shortest]  [Fastest]  [Cheapest]
    Reuse   -------o------------
    Trains    [-]  6  [+]          carries 210 of 240 t a month
    Track     [ Automatic: two tracks           v ]
    Meets a line of yours:  [Pass over it] [Join it]
    Total £ 312,000     Profit about £ 94,000 a year
    [Cancel]                                      [Build]

*Reuse* is a fourth bar: how much the line should use track of the player that is there already. At nothing, the new line only passes over or
under other lines. Further up, existing track counts as cheaper and cheaper than new track, so the line joins it even with a detour.
It only uses track that has room for the extra trains: how many depends on the bar as well. The card says when trains will often wait for
each other, or when the track there is too busy to share. A line with one track can join lines with one or two tracks; a line with two
tracks joins only lines with two.

A place that has a station already gets no new one: the new line uses its platforms, also where trains wait for cargo. Only when waiting
trains take all of them, new platforms are built directly beside the old ones, as part of the same station and connected to its track. A
separate station is the last choice, or when *Reuse* is at nothing. Where other trains wait for cargo already, a new line gets at most one
train more than there are free platforms. A depot joined straight on is avoided, as trains leave it in the direction they came from and get
lost; a depot of the old line that trains pass anyway is better. New depots are not put close to a station where possible: trains use all platforms of a station, and
one that leaves from a platform added later might join the line only behind the depot. For the same reason a platform is not added beside
an old one when trains there would not reach their depot from it. Trains must get in and out of a depot without a turn of 90 degrees.

*Room* is a fifth bar, asked for on 2026-12-29: how much land to keep free beside the platforms (none to four rows), so that the station can grow. The
line and the depot stay out of it, with a detour if needed. It can't stop towns or other companies from building there.

*Trains* starts at the number that carries what the mine produces, within the money there is. *Track* offers:

| Choice | What is built | Good for |
|---|---|---|
| One track | as now | 1 train, or 2 with two platforms at both ends |
| Passing places | one track, with loops where trains meet | 2 to about 5 trains |
| Two tracks | one for each direction, signals at even distances | most busy lines |
| Two tracks, overtaking | as above, with places where a fast train passes a slow one | trains of different speed |
| Three tracks | the third for the direction with loaded trains, with lane changes | very busy lines |

*Automatic* takes the cheapest that carries the chosen number of trains. A choice that is too small for the trains stays possible,
and the card says how many trains it can take.

**Later trains.** *New train* and *Routes* get "One more train", which says so when the line or the platforms are full.

## More options (asked for on 2026-12-29)

The card keeps the few simple choices. *More options* opens a panel with everything else. Each line starts at *Automatic* or another
sensible default and shows what that means for this line ("Automatic: 6 tiles"), so nobody has to open it. A button sets all of them
back. A change is planned again at once, with the new price and number of trains. What does not apply is grey.

| Option | Choices | Default |
|---|---|---|
| Signals | path signals one-way, path signals both ways, block signals; light or semaphore | one-way path signals, light |
| Distance between signals | automatic, or 2 to 20 tiles | automatic: the length of a train |
| Overtaking | left out, see the results of task 7 in the plan; passing places are a choice of track on the card | none |
| Passing places | automatic, or 1 to 6 | automatic: from the number of trains |
| Tracks beside each other | free to deviate, close together | free to deviate |
| Platforms | automatic, or 2 to 4 (length: not yet) | automatic: from the trains and their loading time |
| Stations | use the old one, add platforms to it (or use it when there is no room), new station | use the old one |
| Crossing old lines | automatic, bridge or tunnel only | automatic |
| Depot | automatic, new, use an old one | automatic |

A choice only appears once the planner can really do it: first the distance between signals, platforms, stations, crossings and depot;
passing places and overtaking together with those tasks. The choices are kept for the next line, on this device only.

## Stations

Number of platforms follows from the trains and the loading time. Up to two: trains leave the way they came, with a crossover in
front. More: trains drive through, where there is room, otherwise the same as for two. A station of the player that is at the
right place is extended with platforms, when that is possible without removing anything.

## Crossings and junctions

A new line can meet track that exists. The search knows three ways, and picks by the bars, unless the player chooses on the card:

1. **Pass over or under.** Bridge or tunnel, for all tracks of the new line. No influence on the other line. The default.
2. **Cross on the level,** with path signals before the crossing. Cheap, but trains wait for each other. Only for quiet lines, and
   only when a bridge does not fit.
3. **Join.** The new line ends at a junction with the player's line and uses that line from there. For two tracks the branch that would
   cross the opposite track goes over or under it, when there is room. The player's line has to be of a type the trains can use, and
   must have room for the extra trains; otherwise joining is not offered, and the card says why.

Joining changes track that is in use: signals are added first, and connections last, so trains keep running. Never at track
of others. Roads are crossed on the level, or by bridge when there are many trains.

## How it works

- **Each track is a one-way line of its own.** The first is found as now. Each next one is a new search in the other direction, with
  the same bars, that may not touch the first. Staying beside it is only a mild preference, which decides between ways that are about as
  good: where a detour is cheaper, or a hill, town or river is in between, the tracks part and come together again. So hills, bridges and towns work for every track without new rules. If the second finds
  no way, or a very long one, both are tried again with more room at the stations.
- **Signals:** only path signals, one-way on lines with two tracks or more, at the distance of a train length. Bridges and tunnels have no
  signals inside, so the gap there counts for how many trains fit. Before each junction there is a signal, and after it
  room for a whole train, so nobody waits on the junction.
- **Passing places:** at least a train long. The second track is searched like the way back of two tracks: it shares the first track except at
  the passing places, so it may go around things. The first and the last place can be closer to the stations, where trains wait for a platform.
  There is always one place to wait more than there are trains, or else nothing would move anymore.
- **How many trains fit** comes from the longest gap between signals, the time between passing places, and the platforms with their loading time;
  the smallest counts.
- **Overtaking is the uncertain part.** The game lets a train choose a lane only at a switch, and only sees whether a lane is occupied. This is tried
  first in a small experiment. If fast trains do not really gain time, it is left out, and the player is told why.
  Result (2026-12-30): fast trains gain a lot where they share a line with slow ones and the second lane is at least 40 to 60 tiles long. On a new
  line all trains are equally fast, and gain nothing. So neither overtaking nor three tracks are in *New route*. It could become an offer for a line that is there.
- Building uses the regular commands and the existing queue, so unmodified servers keep working. *Find a way around*, *Keep* and *Remove* work as before.

## Approaches

1. **Proposed: a separate search for each track.** Uses what is tested, and copes with any land. The tracks are not always side by side.
2. *Search for a wide strip.* Neat, but bends, bridges and hills need many special cases, and it finds nothing in tight places.
3. *Put ready-made pieces together.* Reliable pieces, as in the layouts that exist, but they need flat land. Used only for junctions, loops and stations.

## How we know it works

- 30 generated maps for every choice of track, with the number of trains the card promises, two years: no train stuck or lost, price within 5%, profit
  within 30% for at least 75% of the lines. *What is wrong here?* must stay silent.
- One train more than promised must not lead to a jam that lasts.
- Crossing and joining a busy line: its trains keep going, and earn at least 90% of what they did.
- Unmodified server; a complete two-track line on the emulator, upright and sideways.

## Order of work

Each step can be used on its own.

1. Two tracks, signals, more platforms, several trains. With this, passing over existing lines with both tracks.
2. Passing places; *Automatic*; how many trains fit.
3. Joining an existing line and stations, with the *Reuse* bar; crossing on the level.
4. Experiment with overtaking; then overtaking and three tracks.
