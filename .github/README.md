# OpenTTD Touch 3D

**OpenTTD for Android phones, with a 3D view, large buttons and help with building.**

This is a fork of [psyycker/openttd-android](https://github.com/psyycker/openttd-android) ("OpenTTD Touch"), which packages the desktop
version of [OpenTTD](https://www.openttd.org), the open source remake of Transport Tycoon Deluxe, as an Android app. It is unofficial, and not
made by or affiliated with the OpenTTD team or the author of the original app.

[**Download**](https://github.com/leechuck/openttd-android/releases/latest) · [What is different](../docs/android/FORK.md) · [Report a problem](https://github.com/leechuck/openttd-android/issues) · [The original app](https://github.com/psyycker/openttd-android)

<p align="center">
  <img src="../docs/android/screenshots/map.jpg" width="19%" alt="The 3D view with an airport, a railway and a factory">
  <img src="../docs/android/screenshots/track.jpg" width="19%" alt="Planning a railway line, with its price and a Build button">
  <img src="../docs/android/screenshots/menu.jpg" width="19%" alt="The menu, with large buttons near the thumb">
  <img src="../docs/android/screenshots/industry.jpg" width="19%" alt="A mine with its station in the 3D view">
  <img src="../docs/android/screenshots/newtrain.jpg" width="19%" alt="The list of suggested trains">
</p>

## Differences from the original app, in short

| | OpenTTD Touch (original) | This fork |
|---|---|---|
| Map | Classic graphics | 3D, can be turned with two fingers; classic graphics in the settings |
| Touch | Moves a cursor, like a trackpad | Touch things directly; trackpad in the app settings |
| Menus | Those of the desktop | Large buttons near the thumb |
| Building | At once | Shows the place and the price first, and builds after pressing *Build* |
| Help | – | Ready-made track layouts, station reports, tips, suggestions for complete trains, whole new railway lines between two places, reasons why a train is stuck, and a tour of its stops |
| Computer opponents | To download | Four included |

The rules of the game, savegames and multiplayer are those of OpenTTD 16.0. [All differences](../docs/android/FORK.md).

## Install

1. Download the APK from the [latest release](https://github.com/leechuck/openttd-android/releases/latest). It is large, because of the detailed graphics.
2. Open it on the phone, and allow installing apps from your browser or file manager when Android asks.
3. Start **OpenTTD Touch 3D**. On first start it offers a folder for savegames and settings.

It needs **Android 9 or newer** on a 64-bit ARM (arm64) device, with about 1 GB of free space. It is a separate app, so it can be
installed next to the original one. To continue the games of the original app, choose the same folder in both.

New versions are not installed automatically: download the new APK and install it over the old one.

## Licence

OpenTTD, the Android port and everything added here are licensed under the **GNU General Public License version 2**: see
[COPYING.md](../COPYING.md). You may use, change and share it under that licence; it comes without any warranty. The source code of each
release is this repository at the tag of that release.

Some included parts have licences of their own; see [Licences](../docs/android/FORK.md#licences).

## Credits

All credit for the game goes to the [OpenTTD contributors](../CREDITS.md), and for the Android port to
[psyycker](https://github.com/psyycker/openttd-android). Please report problems with this fork [here](https://github.com/leechuck/openttd-android/issues), not to them.
The changes in this fork were written with the help of an AI model (Claude).

To build it yourself, see [os/android/README.md](../os/android/README.md#building). OpenTTD's own readme is [here](../README.md).
