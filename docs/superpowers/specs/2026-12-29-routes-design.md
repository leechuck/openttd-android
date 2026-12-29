# Routes: design (2026-12-29)

Robert asked for this step together with *What is wrong here?* ("Build both"). He has not seen this page before it was built.

**Why.** A route is only visible as a list of orders. Where a train goes, and what happens at each stop, has to be put
together from several windows. Useful orders exist, but in menus that are hard to find on a phone.

**Decided by Robert.** Look at a route by jumping through its stops. "Go straight to ..." and "stop for service" can be
added to automatic routes. The rest is Claude's proposal.

## What the player sees

*Route* in the window of a train, and *Vehicles* > *Routes*: a list of all train routes, with the number of trains and the profit.

    Route of Train 12                                    x
    Stop 1 of 2: Fenbury Woods
    Waits for a full load. 45 t of coal waiting, rating 62%
    62 tiles to Tarn Halt. 3 trains use these orders
    [ < ]            [ Go here now ]                 [ > ]
    [Go straight]   [Service after this]          [Orders]

- `<` and `>` move the map to the previous or next stop. The way between all stops is coloured.
- *Go here now*: this train goes straight to this stop, leaving out the ones before it. Its orders stay as they are.
- *Go straight* (on or off): trains do not stop at stations they pass on the way. Applies to the whole route.
- *Service after this* (on or off): after this stop, trains visit the depot nearest to it if they need service.
  Trains do not need service in games without breakdowns, unless the settings say otherwise.
  If there is none, the card says so.
- Trains that share orders change together; the card says how many.

## Approaches

1. **Chosen: a card of its own.** Few large buttons, the same style as *What is wrong here?*.
2. *More buttons in the window with orders.* That window is already the most crowded one on a phone.

## Limits

Trains only. Only regular commands for orders. No points to pass through yet: these need a place on the map to be chosen,
and *Orders* can do that.

## How we know it works

Made-up games: skipping, both switches on and off, no depot, trains that share orders. The train still visits all stops, and
gets its service. Emulator for the card, unmodified server for the commands.
