# Guided first game: design (2026-12-30)

**Why.** Somebody who has never played OpenTTD does not know what to do first. Decided by Robert: a tutorial, for the final way of playing. The rest here is
Claude's proposal; Robert tries it on the phone.

## What the player sees

*First Game* is the first button of the main menu. It opens a ready-made, small map with a coal mine and a power plant close together. A card at the top says
one thing at a time, in one or two sentences. What to touch is highlighted. When the player has done it, the next card comes by itself.

    +------------------------------------------+
    | 3 of 10   Your first railway         [x] |
    | Touch the coal mine, where the pin is.   |
    | [Skip]                                   |
    +------------------------------------------+

| Step | Card | Goes on when |
|---|---|---|
| 1 | Look around: one finger moves the map, two zoom and turn it | the map was moved and zoomed |
| 2 | Open *Build* | the menu is open |
| 3 | Choose *New route* | the window is open |
| 4 | Touch the coal mine | it is chosen |
| 5 | Touch the power plant | it is chosen |
| 6 | Price and profit; the bars change the line; touch *Build* | building has begun |
| 7 | The train fetches coal. Make time go faster | the first money has come in |
| 8 | The first money. A second line on your own, between the two towns with a pin | a train runs on another line |
| 9 | *Tips* says what could be better, a red mark shows where a train is stuck | the tips are open |
| 10 | The end; the game goes on | *Done* |

**It would have failed if** a player gets stuck at a card, the card hides what to touch, or it teaches something that is not the usual way.

## How it works

- The map is a savegame that is installed with the game, like the one behind the main menu. The settings of the player for new games stay as they are.
  It has no competitors, breakdowns or disasters.
- Each step only looks at the game: is this window open, does this train exist. So a player may do things in another order, or on their own; then steps are passed over.
  Nothing is blocked. *Skip* goes on without doing it, the cross ends the tutorial.
- When a window that is needed was closed, the card goes back to how to open it.
- Where the player is, is a setting of this device (not in savegames). The game is recognised by its map, so it goes on after loading it again.
- Only with the large buttons, and only alone, never online.

## Approaches

1. **Proposed: cards of the game itself**, which know the windows and buttons.
2. *A game script.* The game has goals and highlights for scripts, but these do not know the large buttons, *New route* or the 3D map.
3. *A page with help.* Cheap, but nobody reads it.

## Checked by

Playing all steps on the emulator, upright and sideways; closing windows in between; loading the game half way; skipping everything; another game shows no card.

## The map

`media/baseset/first_game.dat` is a savegame of a generated temperate map: 256x256, seed 465, 1985, very flat, few lakes, no breakdowns, disasters, inflation or
competitors. Chosen from 108 candidates on 600 generated maps, after building both lines on each of them: coal for about £29,000, passengers for about £33,000, with
£100,000 to begin with. The numbers of the industries and towns are in `first_game.cpp`; another map needs other ones.
