vigemtux is a stand-in for the ViGEmBus driver that works in Wine and Proton. With it, Windows mods that make a virtual Xbox 360 or DualShock 4 controller also work on Linux. It needs no root, and it changes nothing outside the prefix of the game you install it for.

This is the first release.

## Install

You need Python 3, and a game that you play with Proton.

1. Download `vigemtux-@VERSION@.tar.gz` below and unpack it anywhere:

   ```sh
   tar -xf vigemtux-@VERSION@.tar.gz
   cd vigemtux-@VERSION@
   ```

2. Start the game once with Proton, then close it.
3. Install vigemtux for that game. The number is the game's Steam app ID, which is in the address of its store page:

   ```sh
   ./vigemtux install 5356470
   ```

   It checks itself at the end and says "Done" if a pad works. If not, it takes everything out again.

## Use

There is nothing to start. Play the game as always, and the mod finds the driver by itself. **Don't run the mod's own ViGEmBus installer.**

| | |
| --- | --- |
| Is it installed? | `./vigemtux status 5356470` |
| Update | download the new version, and `install` again |
| Remove | `./vigemtux uninstall 5356470` |

If the game listens to the wrong controller, turn off Steam Input for it: in the game's properties in Steam, under *Controller*, choose *Disable Steam Input*. The [README](https://github.com/Patola/vigemtux/blob/v@VERSION@/README.md) has more help, and explains prefixes of games that aren't from Steam.

## Good to know

- The program that makes the pad and the game have to run in the same prefix. Mods inside a game do. DS4Windows for native Linux games does not work.
- The automated tests pass on Proton 11.0 and Proton Renegade 11.0.
- The only real game played with it so far is Playable Archive with its VR mod, on Proton 11.0, with a Steam Frame and a Meta Quest 3. That was the last test build before this release; since then, only how a pad appears in Raw Input was fixed. The DualShock 4 pad has not been tried with a real game yet.
- 32-bit prefixes don't work. 32-bit games in the 64-bit prefixes that Proton makes do.
- vigemtux isn't connected with ViGEmBus or its authors. Please don't report problems with it there.

## Something doesn't work?

[Open an issue](https://github.com/Patola/vigemtux/issues) and say which game and mod it is, and which version of Proton you use. Please add what `./vigemtux status` says about the game. If you can, also put `PROTON_LOG=1` in front of the game's launch options (if there are none, use `PROTON_LOG=1 %command%`), start it once, and add the lines with `vigemtux:` from `~/steam-<app ID>.log`.
