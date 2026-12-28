# 3D view and a phone interface: design (approved 2026-12-28)

**Why.** The first round made the desktop interface usable with fingers, but it is still toolbars and windows made for
a mouse, in landscape only, with graphics in the style of the 90s. Track is hard to see between everything else.

**Goal.** A game that looks and handles like a phone game of today, in portrait and landscape, with the full OpenTTD
simulation underneath.

**Not a goal.** Changing game rules, savegames or the network protocol. Public servers and old savegames must keep working.
The desktop build stays as it is.

## Approaches considered

1. *Better sprites.* OpenGFX2 is already the most modern free set. The view stays fixed and pixelated.
2. *Sprites with light, shadows and water effects.* Cheap, but the view still cannot turn and it still looks old.
3. *A new game on another engine.* Best tools, but loses the simulation, savegames, servers and 20 years of testing.
4. **Proposed: a 3D renderer inside OpenTTD.** The simulation is untouched; only the drawing of the main map and the interface
   are replaced. Somebody made a 3D view of OpenTTD on the desktop in 2019, so it can be done.

## 3D view

- OpenGL ES 3.0, in the context the app already has. The scene is drawn first, the interface on top of it; the video buffer
  gets transparency where the map shows through.
- The map is cut into chunks of 16x16 tiles. The mesh of a chunk is made again when one of its tiles changes, hooked into
  `MarkTileDirtyByTile()`. Far chunks get simpler meshes, without trees.
- Vehicles are drawn from their position and direction each frame, moved smoothly between game ticks.
- Which tile is touched follows from a ray through the finger, replacing `TranslateXYToTileCoord()` for this view.
- One sun with a shadow map, soft sky light, fog in the distance, low-poly models with plain colours.
- Models: land, track, roads and bridges are generated. Buildings, industries, trains and trees come from CC0 model sets
  (Kenney's train and city kits) where they fit, the rest is generated from size, height and colour. The licence and
  formats of each set are to be checked at its own page before use.
- Things from NewGRF add-ons have no 3D model and get the generic one of their kind. The sprite view remains as a setting.

## Tracks

A button fades the scenery to pale paper, flattens buildings and trees, and shows the rails as wide coloured lines through
hills: free, reserved or occupied, and later speed and where trains wait. Trains and stations keep their colours and are larger.

## Interface

- No toolbar and no windows for everyday things. A dock with four buttons within reach of the thumb: Build, Trains, Tracks, Tips.
  At the bottom in portrait, at the side in landscape.
- Touching a thing opens a card about it, with the two or three actions that matter.
- Building: slide a finger, see the track and the price, then confirm. One finger builds, two move the view.
- Two fingers scroll, zoom and turn. A compass turns back to north.
- The screen turns with the phone, unless the phone is locked to one orientation.
- **Nothing is dropped.** Every function of the desktop toolbars has a place in the menus of the dock. The first level shows the
  few most-used items, large; the others are behind "More" in the same menu, grouped the way the desktop groups them. The order
  is fixed (what most players use most first), so things stay where the thumb expects them. Functions without a card of their
  own open the existing window.

## Order of work

1. The real map in 3D: land, water, trees, roads, track, trains, simple buildings; turning, touch, portrait. Existing interface on top.
   Measure on the phone: 60 frames per second when moving over a 256x256 map; if that fails, reconsider before going on.
2. Highlighting of tracks.
3. The dock, cards and drawing of track with confirmation.
4. Stations, industries, vehicles and houses with their own models; day and season.

Every step is playable by itself.

## Mock-up

`docs/superpowers/mockups/2026-12-28-3d-preview.html`: open in a browser. Sample data, no real game behind it.
