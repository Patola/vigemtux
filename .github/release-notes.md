vigemtux is a stand-in for the ViGEmBus driver that works in Wine and Proton. With it, Windows mods that make a virtual Xbox 360 or DualShock 4 controller also work on Linux. It needs no root, and it changes nothing outside the prefix of the game you install it for.

**See it in action:** [MOUSE: P.I. For Hire in VR](https://youtu.be/hBZJfhKww8A), on Arch Linux with a Steam Frame, and [Resident Evil Requiem in VR](https://youtu.be/U-Ccv1crkUc), on CachyOS with a PlayStation VR2, by André Luis.

New in this version: **`--manual` installs it for a game in any folder**, for example one from GOG that you set up yourself, without a launcher:

```sh
vigemtux install --manual ~/Games/some-game
```

The folder can be the game's Wine prefix, or one that has the prefix in it. The README tells [how to find the prefix](https://github.com/Patola/vigemtux/blob/v@VERSION@/README.md#any-other-game) if you don't know where it is.

The driver is the same as in 0.2 and 0.3, so there is no need to install it again for games that have one of those. Version 0.1 doesn't work with Wine after 11.0.

## Install

Download the file for your distribution below, and install it:

| | |
| --- | --- |
| Arch, CachyOS, Manjaro | `sudo pacman -U vigemtux-@VERSION@-1-any.pkg.tar.zst` |
| Debian, Ubuntu, Mint | `sudo apt install ./vigemtux_@VERSION@-1_all.deb` |
| Fedora | `sudo dnf install ./vigemtux-@VERSION@-1.noarch.rpm` |
| openSUSE | `sudo zypper install --allow-unsigned-rpm ./vigemtux-@VERSION@-1.noarch.rpm` |
| SteamOS, Bazzite and all others | `tar -xf vigemtux-@VERSION@.tar.gz`, then write `./vigemtux` in the unpacked folder wherever it says `vigemtux` below |

The packages are not signed, so your package manager may warn you about that. `sha256sums.txt` has the checksums. The `PKGBUILD` is for those who prefer to run `makepkg -si` themselves.

Then install the driver for each game that needs it, without `sudo`:

1. Start the game once, then close it.
2. Give a part of its name:

   ```sh
   vigemtux install playable archive
   ```

   It checks itself at the end and says "Done" if a pad works. If not, it takes everything out again.

`vigemtux list` shows all games it can find: those in Steam, Heroic (Epic, GOG and Amazon), Legendary, Rare, Lutris, Bottles, Faugus and umu. For any other game, use `--manual` with a folder.

## Use

There is nothing to start. Play the game as always, and the mod finds the driver by itself. **Don't run the mod's own ViGEmBus installer.**

| | |
| --- | --- |
| Is it installed? | `vigemtux status playable archive` |
| Update | install the new package, then `vigemtux install` again for each game |
| Remove | `vigemtux uninstall playable archive`; do this before you remove the package |

If the game listens to the wrong controller, turn off Steam Input for it: in the game's properties in Steam, under *Controller*, choose *Disable Steam Input*. The [README](https://github.com/Patola/vigemtux/blob/v@VERSION@/README.md) has more help.

## Good to know

- The program that makes the pad and the game have to run in the same prefix. Mods inside a game do. DS4Windows for native Linux games does not work.
- The automated tests pass on Proton 11.0, Proton Renegade 11.0, and Wine 11.23 without Proton.
- Three real games are known to work with it so far, all with VR mods: MOUSE: P.I. For Hire, Resident Evil Requiem and Playable Archive. We don't know yet of a game from another launcher than Steam, or of one that uses the DualShock 4 pad.
- 32-bit prefixes don't work. 32-bit games in the 64-bit prefixes that Proton makes do.
- vigemtux isn't connected with ViGEmBus or its authors. Please don't report problems with it there.

## Something doesn't work?

[Open an issue](https://github.com/Patola/vigemtux/issues) and say which game and mod it is, and which version of Proton you use. Please add what `vigemtux status` says about the game. If you can, also put `PROTON_LOG=1` in front of the game's launch options (if there are none, use `PROTON_LOG=1 %command%`), start it once, and add the lines with `vigemtux:` from `~/steam-<app ID>.log`.
