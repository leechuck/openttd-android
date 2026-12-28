# Playing with fingers: design

**Goal.** Make OpenTTD comfortable on a phone screen (about 6 inch, landscape): touch the thing you mean,
buttons large enough to hit, everything reachable without a keyboard.

**Not a goal.** Changing game rules, savegames or multiplayer; a different game for beginners.
The desktop build must behave exactly as before.

## Approaches considered

1. *Improve the trackpad* of the original port (a finger pushes a cursor). Precise, but indirect: every action
   is two steps, and it hides that this is a touch screen. Kept as an option in the app settings.
2. *Buttons in Java over the game.* Large, but they know nothing about the game (is a tool selected?) and cover it.
3. **Chosen: direct touch inside the game.** The game knows what is under the finger, so the same movement can
   scroll a map, scroll a list, move a window or build, and the layout can be enlarged at the source.

## Gestures

| Touch | Effect |
|---|---|
| Tap | Click; snaps to a button or vehicle right next to the finger |
| Drag on map / list / window | Scroll the map / scroll the list / move the window |
| Drag with a building tool | Build from where the finger went down |
| Slide with a tool that places one thing | Aim; places where the finger is lifted |
| Second finger while building | Cancel this drag, scroll and zoom instead |
| Two fingers | Scroll and zoom, never builds |
| Hold | Explain a button, or show information on a tile |
| Hold, then drag | Drag an item (vehicle in depot, order in list) |

## Layout

- Interface scale suited to a phone (screen counts as 640x360 rather than 640x480), limited by screen density.
- Minimum sizes in dp for toolbar buttons, close box, scrollbars, menu entries and rows.
- Shade and default-size boxes are left out of title bars.
- Windows higher than the screen can be moved up by dragging any part of them.
- Touch bar, bottom right: Ctrl, Cost? (Shift), and Stop tool / Close.

## Code

- `src/touch_gesture.*`: recognises gestures; no dependency on the game; unit tests in `src/tests/touch_gesture.cpp`.
- `src/touch_gui.cpp`: applies gestures to the game; the touch bar.
- `Window::IsPointPlacement()`: whether the selected tool places one thing or works along a drag.
- `TouchDp()`: minimum size of touchable things; 0 on the desktop.

## Additions

- Ready-made layouts: `rail_design.cpp` generates the tiles (tested without a game), `rail_design_build.cpp` checks everything
  first and then gives the regular commands, one by one on a server because servers limit the rate. There is no command of
  its own on purpose: that would make the app incompatible with all existing servers.
- The report and the rating of a station share `GetStationRating()`, so they cannot disagree.
- Advice is only calculated when the window is opened or refreshed by the player.
- Multiplayer uses the existing public servers and their list. A default player name is made up, as joining is refused without one.
- Drawing: only changed rows are uploaded to the GPU, and nothing for palette animation. Before, the complete screen was
  sent about 30 times per second while water was visible.
