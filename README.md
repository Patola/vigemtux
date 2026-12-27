# vigemtux

ViGEmBus for games that run on Linux with Wine or Proton.

Many Windows mods and tools make a virtual Xbox 360 or DualShock 4 controller
with the [ViGEmBus](https://github.com/nefarius/ViGEmBus) driver. That driver
can't run in Wine. vigemtux is a driver that can, and that looks the same to
those programs: they find it, plug in their pad and move its sticks, and the
game sees a controller. The programs don't have to be changed.

[![Watch the video: MOUSE: P.I. For Hire in VR with vigemtux](docs/mouse-in-vr.webp)](https://youtu.be/hBZJfhKww8A)

*[Video](https://youtu.be/hBZJfhKww8A): MOUSE: P.I. For Hire with its VR mod, on Arch Linux
with a Steam Frame. The mod needs ViGEmBus, and vigemtux takes its place. There
are [more games](#games-it-has-worked-with) below.*

It is a new program, not a port. The driver runs inside Wine only, needs no root
and changes nothing outside the prefix of the one game you install it for. (A
prefix is the folder where Wine keeps the Windows side of a game.)

## Is it for me?

Yes, if a mod for a Windows game tells you to install ViGEmBus, and you play the
game with Proton or Wine. It doesn't matter whether the game is from Steam, Epic,
GOG or anywhere else. **The program that makes the pad and the game have to run in
the same prefix.** Mods inside the game always do.

No, if you want a virtual pad for all of Linux. The pad exists only inside that
one prefix. Running DS4Windows in Wine and playing a native Linux game, or a
game in another prefix, does not work and is not planned.

## What works

| | |
| --- | --- |
| Xbox 360 pad: sticks, triggers, all buttons | works |
| Read by the game through XInput, Windows.Gaming.Input, Raw Input or HID | works |
| Rumble, from the game back to the program | works |
| Player number (LED and `vigem_target_x360_get_user_index`) | works, see [below](#which-player-am-i) |
| Several pads, several programs at once | works |
| 32-bit programs and games | works, in the 64-bit prefixes Proton makes |
| DualShock 4 pad: input, rumble, light bar, raw reports | works in tests as a HID device; not tried with a game |
| Steam Input's own pad next to it | works in a simulated test, see [below](#which-player-am-i) |
| 32-bit prefixes | don't work |
| Wine older than 8.0 | not tried |
| Audio of the DualShock 4 | is missing, as in ViGEmBus |

"Works" means that the automated tests check it. They cover the driver and the
original `ViGEmClient.dll`, not real games. Those are in the
[next section](#games-it-has-worked-with).

This version passed all of the tests with Proton 11.0, Proton Renegade 11.0, and
Wine 11.23 without Proton. Builds before the first release also passed with
Proton 10.0, 9.0 and Hotfix, GE-Proton 11-14, 10-34, 9-26 and 8-32, and
proton-cachyos 11.0. Version 0.1 doesn't work with Wine after 11.0.

## Games it has worked with

Click a picture to watch the video.

| MOUSE: P.I. For Hire | Resident Evil Requiem |
| --- | --- |
| [<img src="docs/mouse-in-vr.webp" width="400" alt="Video of MOUSE: P.I. For Hire">](https://youtu.be/hBZJfhKww8A) | [<img src="https://i.ytimg.com/vi/U-Ccv1crkUc/hq720.jpg" width="400" alt="Video of Resident Evil Requiem">](https://youtu.be/U-Ccv1crkUc) |
| [VR mod by Astienth](https://github.com/Astienth/VR-Mods-Projects), with a Steam Frame (SteamVR) on Arch Linux, Proton 11.0 | VR mod, with a PlayStation VR2 on CachyOS. Played and filmed by [André Luis](https://www.youtube.com/@alwbanha) |

It has also worked with **Playable Archive** with a VR mod, on Arch Linux and Proton
11.0, with a Steam Frame (SteamVR) and a Meta Quest 3 (WiVRn).

Does it work with your game too? [Tell us](https://github.com/Patola/vigemtux/issues)
which game and mod it is, and what you played it on. Videos are welcome.

## Install

Take the file for your distribution from the
[latest release](https://github.com/Patola/vigemtux/releases/latest) and install
it:

| | |
| --- | --- |
| Arch, CachyOS, Manjaro | `sudo pacman -U vigemtux-*.pkg.tar.zst` |
| Debian, Ubuntu, Mint | `sudo apt install ./vigemtux_*.deb` |
| Fedora | `sudo dnf install ./vigemtux-*.rpm` |
| openSUSE | `sudo zypper install --allow-unsigned-rpm ./vigemtux-*.rpm` |
| SteamOS, Bazzite and all others | unpack `vigemtux-….tar.gz` anywhere: `tar -xf vigemtux-*.tar.gz` |

The packages are not signed, so your package manager may warn you about that. The
archive needs Python 3, which nearly every distribution has already. With it, go
to the unpacked folder and write `./vigemtux` wherever it says `vigemtux` below.

That only puts the `vigemtux` command on your computer. **Now install the driver
for each game that needs it,** without `sudo`:

1. Start the game once, so that it has a prefix, and close it.
2. Give a part of the game's name:

   ```sh
   vigemtux install playable archive
   ```

When it is done, it plugs in a pad and checks that XInput sees it move. If that
fails, it takes everything out again. It refuses to do anything while the game
is running, and if the prefix has a real ViGEmBus already.

### Which games does it find?

Those in Steam, also ones you added there by hand, and in Heroic (Epic, GOG and
Amazon), Legendary, Rare, Lutris, Bottles, Faugus and umu. It only reads what
these programs have noted down about prefixes, and changes nothing there.
`vigemtux list` shows all of them, with their IDs, and `vigemtux list mouse`
those with "mouse" in the name. An ID works in place of the name; in Steam, it is
the app ID, the number in the address of the store page.

If several games share a prefix, they all get the driver. The installer tells you
which ones those are.

### Any other game

Some games are in none of these launchers, for example one from GOG that you
installed with its own setup program, into a folder you chose. Then use
`--manual` with a folder in place of the name:

```sh
vigemtux install --manual ~/Games/some-game
```

The folder can be the prefix itself, which is the one with `drive_c` in it, or
one that has the prefix in it, up to four levels down. If there are several
prefixes, vigemtux lists them, and you choose one. `status` and `uninstall` take
`--manual` as well.

**If you don't know where the prefix is:** it isn't always in the folder of the
game. Start the game, and while it runs, type this into a terminal:

```sh
grep -zhs '^WINEPREFIX=' /proc/[0-9]*/environ | sort -zu | tr '\0' '\n'
```

This shows the prefix of every Windows program that is running at the moment.
Close the game, and give vigemtux what comes after `WINEPREFIX=`:

```sh
vigemtux install --manual "/mnt/games/My GOG Game/prefix"
```

vigemtux uses the Proton or Wine that last ran the game, or that its launcher
would use. If it can't tell, it asks you to add that yourself. Give the wine
program, or the folder of a Wine or Proton build:

```sh
vigemtux install --manual ~/Games/some-game --wine /usr/bin/wine
```

## Use

There is nothing to start. Play the game as always; the driver starts together
with it, and the mod finds it by itself.

- **Don't run the mod's own ViGEmBus installer.** You don't need it.
- The mod may need something else, which has nothing to do with vigemtux. Mods
  that use BepInEx, for example, need this in the game's launch options:
  `WINEDLLOVERRIDES="winhttp=n,b" %command%`. Outside of Steam, set
  `WINEDLLOVERRIDES` to `winhttp=n,b` in the launcher's environment variables.
- `vigemtux status playable archive` tells whether it is installed. Without a
  name it lists all games that have it.
- To update, install the new package or unpack the new archive. Then run
  `vigemtux install` again for each game, over the old one: games keep the
  version they have until you do. `vigemtux status` shows which ones are behind.
- When Proton updates itself, or you choose another one for the game, vigemtux
  stays installed. If the prefix is deleted, it is gone with it.

## Uninstall

```sh
vigemtux uninstall playable archive
```

This removes the driver, its settings, and the records Wine keeps of every pad
that was ever plugged in. Two things stay that any real controller leaves behind
too: Wine's own driver for XInput pads is registered, and DirectInput has a note
that it once saw an Xbox 360 pad.

Removing the package doesn't touch any game, so do this first.

## What it installs, and where

vigemtux is a driver, not a DLL, and it puts nothing into the game's folder. All
of it is in the prefix, in `drive_c/windows/`, where Windows keeps drivers too:

| | |
| --- | --- |
| `system32/drivers/ViGEmBus.sys` | the driver itself |
| `inf/ViGEmBus.inf` | tells Wine which device the driver is for |
| `inf/ViGEmBus.pnf` | Wine's own note about that file |
| `system32/driverstore/filerepository/ViGEmBus.inf_1/` | copies of the `.sys` and `.inf`, which Wine keeps of every driver |

Wine adds a copy of its own `winexinput.inf` to `filerepository` when it sees the
first Xbox pad, as it would for a real one.

In the registry of the prefix, a device named "Virtual Gamepad Emulation Bus
(vigemtux)" makes Wine load the driver. For a game in Steam, the prefix is
`steamapps/compatdata/<app ID>/pfx`, in the library the game is in; for any game,
`vigemtux status` shows the path. Checking the files of the game in Steam, or
updating it, doesn't remove the driver.

The names are those of the original, because programs look for them. **DLLs with
ViGEm in their name come with the mod**, such as `ViGEmClient.dll` or
`Nefarius.ViGEm.Client.dll`. They are what it uses to talk to the driver, so leave
them where they are.

## Which player am I?

Windows gives every Xbox pad a player number. In Wine, each program that uses
XInput hands out the numbers by itself, lowest free number first.

If Steam Input is on for the game and you have a real controller connected,
Steam adds a virtual pad of its own, and Proton always gives that one the number
Steam chose for it. So Steam's pad is player 1, and vigemtux's pad is player 2.
Many games listen to any pad. For one that only listens to player 1, turn Steam
Input off: in the game's properties in Steam, under *Controller*, choose
*Disable Steam Input*.

When a program asks for its pad's number, the driver answers with the one a game
would give it that starts at that moment. A game that was already running, and
saw several pads come and go, may count differently.

Wine without Proton treats Steam's pad like any other, so there the order is up
to Wine.

## If it doesn't work

- **The mod says ViGEmBus is not installed:** check with `status`. If it says so
  too, for example because the prefix was deleted in the meantime, install again.
- **The game ignores the pad:** many games only listen while their window has
  the focus. Click into it once.
- **To see what the driver does,** add `PROTON_LOG=1` to the launch options and
  look for `vigemtux:` in `~/steam-<app ID>.log`. It notes when it starts, and
  when a pad is plugged in, ready (with its player number), and unplugged.
  Outside of Steam, set `PROTON_LOG` to `1` in the launcher's environment
  variables; the number in the file's name may be a different one then. For Wine
  without Proton, set `WINEDEBUG` to `warn+debugstr` and look in the launcher's
  own log.

If that doesn't help, [open an issue](https://github.com/Patola/vigemtux/issues).
Please say which game and mod it is, which version of Proton you use, and add
what `vigemtux status` says about the game and the `vigemtux:` lines from that
log.

## How it works

ViGEmBus emulates a USB device, and Microsoft's own drivers make a controller
out of it. Wine doesn't have those, but it has its own: `winexinput.sys` for
Xbox pads and `winehid.sys` for others. vigemtux has the interface of ViGEmBus
on one side and feeds Wine's drivers on the other.

`ViGEmBus.sys` is a plain kernel driver, but in Wine a kernel driver is a normal
program without special rights. It only calls functions that Windows has too.

| | |
| --- | --- |
| [driver/bus.c](driver/bus.c) | the side programs talk to |
| [driver/pad.c](driver/pad.c) | one pad, and the reports that go through it |
| [driver/xbox.c](driver/xbox.c), [driver/ds4.c](driver/ds4.c) | what each kind of pad looks like |
| [driver/slot.c](driver/slot.c) | finds out what Wine made of a pad |
| [driver/wine.c](driver/wine.c) | finds out what this version of Wine expects |
| [setup/setup.c](setup/setup.c) | the part of the installer that runs in Wine |
| [setup/vigemtux](setup/vigemtux) | the part that runs on Linux |
| [setup/launchers.py](setup/launchers.py) | finds the games of Steam and other launchers |

Wine changed how its own drivers describe a gamepad in version 10.13, and some
builds of Proton 10 have that change as well. vigemtux finds out when it starts,
and does it the way this Wine expects.

It differs from ViGEmBus in a few places:

- An Xbox pad repeats its state when a game opens it through XInput, so that a
  stick that is held at that moment counts.
- A request for rumble of a pad that is gone ends as "cancelled", not as "no such
  device". `ViGEmClient.dll` would ask again without a pause otherwise.
- It writes some of Wine's records about its devices itself, before Wine does.
  Otherwise a game that looks for controllers at the wrong moment can make Wine
  10 and 11 throw out a pad they are just setting up, or even the driver.
- If a program is slow to read, stick movements in between are left out. Button
  presses are not.

## Building

You need the mingw-w64 compiler for 64 and 32 bits. On Arch that is
`mingw-w64-gcc`, on Debian and Ubuntu `gcc-mingw-w64`, on Fedora
`mingw64-gcc mingw32-gcc`.

```sh
./build.sh
```

The result is in `dist/`. That is the same folder as in a release, so install
from there, or copy it anywhere.

To make packages as well, pack an archive and choose from `arch`, `rpm` and
`deb`. They need `makepkg`, `rpmbuild` and `dpkg-deb`, and end up in `build/`:

```sh
./package.sh
packaging/build.sh build/vigemtux-0.4.tar.gz arch deb
```

The `PKGBUILD` in a release also works on its own: put it into an empty folder and
run `makepkg -si` there. It downloads the archive of that release.

To test it, you need `xvfb-run`, and 64-bit and 32-bit libraries for X11 (on
Arch, `lib32-libx11` and `lib32-libxext`):

```sh
tests/run.sh "$HOME/.local/share/Steam/steamapps/common/Proton 11.0"
```

This makes a scratch prefix, installs, runs all tests, uninstalls, and compares
the prefix with one that never had the driver. Your games and your screen are
left alone. It takes two to four minutes. Set `VIGEMCLIENT` to the path of a
`ViGEmClient.dll` from a mod to include the original library.

`tests/test-launchers.py` tests how the installer finds games. It needs only
Python and takes a second.

GitHub builds every change on `master`, runs these tests on Proton Renegade, and
installs the packages on Arch, Debian, Ubuntu, Fedora, AlmaLinux and openSUSE.
`tests/test-package.py` is what it checks them with.

To make a release, set `VERSION` in `setup/vigemtux`, describe what is new in
`.github/release-notes.md`, commit, and push a tag of the same version, such as
`v0.4`. If the tests pass, GitHub publishes the files that it tested.

## Licence

BSD 3-Clause, see [LICENSE](LICENSE), like ViGEmBus. The descriptions of the
DualShock 4 in `driver/ds4.c` come from there. ViGEmBus is the work of Benjamin
Höglinger-Stelzer (Nefarius) and contributors. This project isn't connected
with them, so please don't report problems with it there.
