vigemtux is a stand-in for the ViGEmBus driver that works in Wine and Proton. With it, Windows mods that make a virtual Xbox 360 or DualShock 4 controller also work on Linux. It needs no root, and it changes nothing outside the prefix of the game you install it for.

New in this version: **it finds games from other launchers too**, not only from Steam.

- `./vigemtux install` takes the name of a game, or a part of it. It looks in Steam, Heroic (Epic, GOG and Amazon), Legendary, Rare, Lutris, Bottles, Faugus and umu. For any other game, give the path of its prefix.
- It finds out by itself which Proton or Wine belongs to the game.
- `./vigemtux list` shows all games it can find.
- Prefixes made by umu, which newer launchers use, work now without `--wine`.
- If Heroic or Lutris keep one prefix for Proton and one for Wine in the same folder, it takes the right one.
- It notices when a game from a Flatpak launcher is still running.

Fixed: 0.1 didn't work with Wine after 11.0, for example 11.23. Its installer noticed that, and took everything out again. Proton wasn't affected. If you have 0.1 and it works, you don't need to install again.

## Install

You need Python 3, and a game that you play with Proton or Wine.

1. Download `vigemtux-@VERSION@.tar.gz` below and unpack it anywhere:

   ```sh
   tar -xf vigemtux-@VERSION@.tar.gz
   cd vigemtux-@VERSION@
   ```

2. Start the game once, then close it.
3. Install vigemtux for that game. A part of its name is enough:

   ```sh
   ./vigemtux install playable archive
   ```

   It checks itself at the end and says "Done" if a pad works. If not, it takes everything out again.

## Use

There is nothing to start. Play the game as always, and the mod finds the driver by itself. **Don't run the mod's own ViGEmBus installer.**

| | |
| --- | --- |
| Is it installed? | `./vigemtux status playable archive` |
| Update | download the new version, and `install` again |
| Remove | `./vigemtux uninstall playable archive` |

If the game listens to the wrong controller, turn off Steam Input for it: in the game's properties in Steam, under *Controller*, choose *Disable Steam Input*. The [README](https://github.com/Patola/vigemtux/blob/v@VERSION@/README.md) has more help.

## Good to know

- The program that makes the pad and the game have to run in the same prefix. Mods inside a game do. DS4Windows for native Linux games does not work.
- The automated tests pass on Proton 11.0, Proton Renegade 11.0, and Wine 11.23 without Proton.
- Two real games have been played with it so far, both from Steam, with VR mods, on Proton 11.0: MOUSE: P.I. For Hire and Playable Archive. No game from another launcher has been played with it yet, and the DualShock 4 pad has not been tried with a real game.
- 32-bit prefixes don't work. 32-bit games in the 64-bit prefixes that Proton makes do.
- vigemtux isn't connected with ViGEmBus or its authors. Please don't report problems with it there.

## Something doesn't work?

[Open an issue](https://github.com/Patola/vigemtux/issues) and say which game and mod it is, and which version of Proton you use. Please add what `./vigemtux status` says about the game. If you can, also put `PROTON_LOG=1` in front of the game's launch options (if there are none, use `PROTON_LOG=1 %command%`), start it once, and add the lines with `vigemtux:` from `~/steam-<app ID>.log`.
