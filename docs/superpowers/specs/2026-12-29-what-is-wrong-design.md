# What is wrong here?: design (approved 2026-12-29)

**Why.** When trains stop, the game says "waiting for free path" or "is lost" and leaves the search for the reason to the
player. On a phone, following rails and signals by eye is tedious. *Tips* names some problems, but in general words
("check for missing track, one-way signals, and its orders"), without the place and without a remedy.

**Goal.** Touch a train or station in trouble; see the actual cause in one sentence, the place on the map, and one or two
buttons that help.

**Decided by Robert.** Show the cause of a stuck or unprofitable train on the map, with a fix where that is safe.
He also agreed to do this step now, before *Routes* and *See the flow*, which come earlier in the roadmap.

Everything below that is not in that paragraph is Claude's proposal.

**Not in this version.** Road vehicles, ships and aircraft (they keep the present tips). Building or removing track,
signals or platforms as a fix; that belongs to step 9. Repairs without being asked. No new commands or savegame data:
public servers must keep working.

**It would have failed if** it names a wrong cause with confidence, blames a train that is only waiting its turn, or a
button makes things worse (a crash, a lost train, cargo thrown away).

## What the player sees

A train or station with a problem gets a small mark above it on the 3D map. Touching the mark, or *What is wrong?* in the
window of a train or station, or a line in *Tips*, moves the map there and opens a card:

    Train 12 has been waiting for 24 days                x
    Train 7 is in its way. That one waits at Tarn
    Halt for a full load of coal: 40 of 140 t so far.
    [Leave now]   [Show Train 7]   [Open orders]

On the map: the track from the train to the obstacle in colour, and a pin on the cause.

- One cause per card: the root. If train 12 waits for 9 and 9 for 7, the card of 12 talks about 7.
- Several trains with the same root are one problem: "Train 7 is holding up 4 trains". One mark, at the cause.
- If the cause is not certain, say what is known: "It finds no free way to Tarn Halt". Never guess.
- Nothing wrong: "Train 12 is fine. It is waiting for train 7, which is moving." No mark in that case.
- Marks only for own trains and stations, at most 10 on the map, worst first; a switch in the display settings hides them.
- The card follows the game: solved problems say "Solved" and the mark goes away.

## Causes and buttons

| Cause | Button |
|---|---|
| Stopped by the player, outside or inside a depot | Start |
| Waits for a full load that comes slowly | Leave now (once; the order stays) |
| Trains wait for each other in a circle | Turn around (one train; see below) |
| Way blocked by a train that is broken down or crashed | Nothing to do, only the reason |
| All platforms at the next stop taken | Show the station |
| No way to the next stop: a gap in the track, a one-way signal, or the wrong type of track | Show the place |
| Too few orders, or a stop that no longer exists | Open orders |
| No power on this track | Show the place |
| Breaks down often, is not serviced | Send for service |
| Very old | Send to depot, then the player replaces it |
| Loses money: runs mostly empty, too short a trip, too slow, waits too long | Open orders, or *New train* for this track |
| Station: rating low, too much waiting, nobody comes, stop not used by any train | *New train* for this track |

- Every button is one regular command that the player could give by hand, and is only shown if the game's own check
  accepts it. Nothing is sold, built or removed. "Ignore signal" is never offered, since it can cause a crash.
- *Turn around* is offered only if the train then has a free way to its next stop.

## How the cause is found

1. **Is there a problem?** Every few days of the game, note for each own train whether it has moved. The game's own counter
   is not enough: it stops counting at red signals when turning round there is switched off. The notes are not saved; after
   loading or joining they start again, so the card says "is waiting" without a number at first.
   A mark appears after 10 days of standing still outside of normal loading.
2. **Who is in the way?** From the train along the way it wants to go, to the first signal that is red or path that is
   taken; then the train standing there or holding that path. Repeat from that train: the end of the chain is the root, and
   meeting a train twice is a circle.
3. **No way at all.** Search from the train and from the next stop towards each other. The place where both come closest is
   shown as the gap. If ignoring one-way signals gives a way, the signal is the cause; the same for the type of track.
4. **Loses money.** Compare the last year with what the estimate of *New train* expects for the same trip and train:
   load, travel time and waiting. The largest difference is the cause.
5. **Stations.** The parts of the rating, as in the present report.

Only reading the state of the game, never changing it, so that a client stays in step with the server. Work is
spread over frames: at most 2 ms each.

## Approaches

1. **Recommended: explain, show, and offer safe buttons.** The player stays in charge and learns why trains get stuck.
2. *Explain and show only.* Least risk and about a third less work, but the player still has to find the right window.
3. *Repair by itself.* Least effort for the player, but surprising, and wrong guesses cost money.

## Code

- `trouble.*`: finding causes, without any window, so that it can be tested and used from the console.
- `trouble_gui.*`: the card and the marks.
- `advisor_gui.cpp`: *Tips* takes its lines about trains and stations from `trouble.*`, so that there is one judgement.
- `viewport.cpp`, `view3d*.cpp`: marks; the coloured way and the pin exist already from *New route*.
- `vehicle_gui.cpp`, `station_gui.cpp`: the button.

## How we know it works

- Unit tests for chains, circles and the choice of the root.
- A console command makes each cause of the table on a test map; the answer has to name that cause and place, every time.
- 30 generated maps with healthy lines from *New route*, two years: a mark on a healthy train is an error. Goal: none.
- Every button on every made-up case: the train runs again, or the button was not offered. No crash, no lost train.
- On an unmodified local server: the client stays in step, and the buttons work.
- 500 trains on a large map: no more than 2 ms per frame on the phone.

## Order of work

1. Finding the cause for trains that stand still, with the console command and tests.
2. Card, coloured way and buttons; the button in the train window.
3. Marks on the map; *Tips* uses the same causes.
4. No way at all; loses money; stations.

## Left to the builder

Texts, icon and size of the marks, the number of days before a mark appears, colours.

## As built (2026-12-29)

- The reason for a loss comes from what was seen of the train (waiting, empty, short trips), not from a comparison with
  the estimate of *New train*.
- Low ratings are in *Tips* and in the report of a station; only stations that nobody serves get a mark.
- Marks are only in the 3D view. Station windows keep their *Report* button, which begins with what is wrong.
- A track that ends, or a signal the wrong way, is only marked after 10 days without progress.
- On a phone, news wait while a card or *Tips* is open, and the window of the train closes when its card opens.
- Checked: 18 made-up troubles, 120 healthy lines on 30 maps without a wrong mark, 149 trains judged in 2.7 ms.
