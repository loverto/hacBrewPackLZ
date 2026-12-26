# hacBrewPackLZ

> **Unofficial Switch service preview · 1.5.7 r4.** This fork adds an optional
> [local install service](store-service/README.md), twelve Switch interface
> languages and a [package handoff](switch/UPDATE_HANDOFF.md). See the service
> guide for compatibility, offline builds and tests. The badges, downloads and
> automatic updates below refer to [upstream hacBrewPackLZ](https://gitlab.com/ismaellozanoperezserrano/hacbrewpacklz).

[![Newest release](https://gitlab.com/ismaellozanoperezserrano/hacbrewpacklz/-/badges/release.svg)](https://gitlab.com/ismaellozanoperezserrano/hacbrewpacklz/-/releases) [![Build](https://gitlab.com/ismaellozanoperezserrano/hacbrewpacklz/badges/main/pipeline.svg)](https://gitlab.com/ismaellozanoperezserrano/hacbrewpacklz/-/pipelines)

Makes Switch games smaller. It rebuilds NSP, NSZ, XCI and XCZ files as NSPs whose game data is **LZ4 compressed**, using the compression the console's firmware reads by itself, so games play as normal with nothing to unpack. It can also merge a game with its update, extract games to folders, and tell you how much each one would save before you start.

Your original files are never changed.

There's also a **[version for the Switch itself](switch/README.md)** (beta), which needs no PC and can compress games that are already installed, and an **Android app** that does what the PC version does on a phone or tablet.

## Download

Pick where you'll use it. Each link gets the newest version, and it keeps itself up to date from then on.

| On | Download | Then |
|---|---|---|
| Windows | [hacBrewPackLZ for Windows](https://gitlab.com/ismaellozanoperezserrano/hacbrewpacklz/-/releases/permalink/latest/downloads/hacbrewpacklz-gui.exe) | Put your `prod.keys` in the same folder, and open it. There's nothing to install. |
| Switch | [hacBrewPackLZ.nro](https://gitlab.com/ismaellozanoperezserrano/hacbrewpacklz/-/releases/permalink/latest/downloads/hacBrewPackLZ.nro) | Copy it into the `switch` folder on your SD card, and open it from the homebrew menu. [More](switch/README.md) |
| Android | [hacBrewPackLZ for Android](https://gitlab.com/ismaellozanoperezserrano/hacbrewpacklz/-/releases/permalink/latest/downloads/hacbrewpacklz-android.apk) | Open it on the phone, and let Android install it when it asks. |
| Mac | [Apple chip](https://gitlab.com/ismaellozanoperezserrano/hacbrewpacklz/-/releases/permalink/latest/downloads/hacbrewpacklz-macos-arm64) or [Intel](https://gitlab.com/ismaellozanoperezserrano/hacbrewpacklz/-/releases/permalink/latest/downloads/hacbrewpacklz-macos-x64) | See *Opening it on a Mac* below. |
| Linux | [hacBrewPackLZ for Linux](https://gitlab.com/ismaellozanoperezserrano/hacbrewpacklz/-/releases/permalink/latest/downloads/hacbrewpacklz-linux-x64) | Run `chmod +x hacbrewpacklz-linux-x64`, then run it in a terminal. |

Keys aren't included: you need your own `prod.keys`, from your Switch with Lockpick_RCM.

<details>
<summary>Opening it on a Mac</summary>

To see which Mac you have, open the Apple menu, then **About This Mac**. **Chip: Apple M1** (or M2, M3...) means Apple chip. **Processor: Intel** means Intel.

macOS won't open a program from the internet that isn't from a known developer, so the first time, open **Terminal** and paste this in, for an Apple chip:

```
cd ~/Downloads; xattr -d com.apple.quarantine hacbrewpacklz-macos-arm64; chmod +x hacbrewpacklz-macos-arm64; codesign -s - hacbrewpacklz-macos-arm64
```

Or for Intel:

```
cd ~/Downloads; xattr -d com.apple.quarantine hacbrewpacklz-macos-x64; chmod +x hacbrewpacklz-macos-x64
```

From then on, double click it in Downloads. Put your `prod.keys` in the same folder. To install games on your Switch from the Mac, see [Installing on the Switch](#installing-on-the-switch-from-a-pc-or-phone): it's over Wi-Fi.

</details>

<details>
<summary>The other files on the Releases page</summary>

- `hacbrewpacklz.exe` is the Windows version for a console window and the command line. Most people want the one above.
- `hacbrewpacklz-update.txt` and `.sig` are for the built-in updater. You don't need them.
- **Source code** is the program's source, not something to run.

All of them are on the [Releases page](https://gitlab.com/ismaellozanoperezserrano/hacbrewpacklz/-/releases).

</details>

## How to use it

1. Open `hacbrewpacklz-gui.exe`, or double click `hacbrewpacklz.exe`.
2. Drop your game files or folders on it. Give a game and its update together and they become one game.
3. **Analyze** shows how much each would save. Only the ones worth it stay ticked.
4. **Compress**. The new files go beside the originals, named like `Horizon Chase Turbo [01009EA00B714000][v1572864][3DLC][LZ4].nsp`. **File names**, in the options, says which of those parts a name has.

On Android it's the same: the first time, choose your `prod.keys` and allow access to your files, then add games with the **+** at the top.

From a command line:

```
hacbrewpacklz analyze -k prod.keys "D:\My Games"
hacbrewpacklz convert -k prod.keys "D:\My Games" --nspdir "D:\Compressed"
hacbrewpacklz extract -k prod.keys "Game.nsp" --outdir "D:\Extracted"
```

`hacbrewpacklz --help` lists every option.

## Installing on the Switch from a PC or phone

There's no need to compress the games on the PC first: send them as they are, and the Switch app compresses them as it installs them. Compressing on the PC first is quicker on the Switch, as it then only has to install them.

1. In the GUI, add the games and press **Send to Switch**, beside **Compress**. It shares every game on the list, the ones under Done too, whatever's ticked. On the home screen press **S**, or run `hacbrewpacklz send "D:\Compressed"`. On Android it's under the arrow beside **Compress**. It shares only the game files and folders it's given, so a file like prod.keys is never offered to the Switch.
2. On the Switch, open [hacBrewPackLZ](switch/README.md), and the games come up on **Game files**.
3. Tick the games and press X.

Over Wi-Fi, the PC or phone and the Switch have to be on the same network, and Windows may ask to let it through the firewall. Over a USB cable:

- Windows needs the WinUSB or libusbK driver for the Switch, which [Zadig](https://zadig.akeo.ie) installs, the same one DBI uses.
- Linux needs libusb, which nearly every Linux has, and this rule, once, so your user can use the Switch:

  ```
  echo 'SUBSYSTEM=="usb", ATTRS{idVendor}=="057e", ATTRS{idProduct}=="3000", MODE="0666"' | sudo tee /etc/udev/rules.d/70-hacbrewpacklz.rules
  sudo udevadm control --reload-rules && sudo udevadm trigger
  ```

- A Mac needs libusb, which [Homebrew](https://brew.sh) installs: `brew install libusb`.

From a phone, use Wi-Fi.

## Before you install a compressed game

- **The console needs sigpatches, and system version 12.0.0 or newer.**
- **Uninstall the game's old update first.** An update only works with the original game it was made for, so installed over a compressed game, it stops it starting until the Switch app makes it part of it. On a PC, give a new update to this app with the game. A game compressed alone takes any later update. One compressed with its update in it usually does too, but a later update can need the original game, so keep its file. See [Updating a game](docs/help.md#updating-a-game).
- Games that are already packed tightly can come out the same size or larger. Analyze tells you first.

## Updates

The program checks for new versions by itself, and only installs ones signed by this project. `hacbrewpacklz update` does it by hand. On Android, it downloads and checks the new version, and Android asks before installing it.

## More

- [Help](docs/help.md): a game that won't start, updating a compressed game, missing keys, and reporting a problem.
- [Everything in detail](docs/details.md): how the estimate works, every option, what changes in a converted game, how it's built and tested.
- [Tests](tests/README.md)
- [Contributing](CONTRIBUTING.md): reporting a problem, asking for something new, and building it yourself.
- [Changes](CHANGELOG.md) in each version.

## License and credits

hacBrewPackLZ is under the GPL, version 2: see [LICENSE](LICENSE). The Switch app also has:

- [libusbhsfs](https://github.com/DarkMatterCore/libusbhsfs), built with NTFS and ext4 support, which is under the GPL, for USB drives;
- the [QR Code generator library](https://github.com/nayuki/QR-Code-generator) by Project Nayuki, under the MIT license, for the QR codes in Help;
- the [Inconsolata](https://github.com/googlefonts/Inconsolata) font, under the SIL Open Font License 1.1, for Look inside.

Each one's own license is with it in `switch/third_party`.
