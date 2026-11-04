# hacBrewPackLZ

Makes Switch games smaller. It rebuilds NSP, NSZ, XCI and XCZ files as NSPs whose game data is **LZ4 compressed**, using the compression the console's firmware reads by itself, so games play as normal with nothing to unpack. It can also merge a game with its update, extract games to folders, and tell you how much each one would save before you start.

Your original files are never changed.

There's also a **[version for the Switch itself](switch/README.md)** (beta), which needs no PC and can compress games that are already installed, and an **Android app** that does what the PC version does on a phone or tablet.

## Download

Get it from the [Releases page](https://gitlab.com/ismaellozanoperezserrano/hacbrewpacklz/-/releases). Each build is a single file. Keys aren't included: put your own `prod.keys` beside the program.

| File | For |
|---|---|
| `hacbrewpacklz-gui.exe` | Windows, with windows and buttons |
| `hacbrewpacklz.exe` | Windows, in a console window or on the command line |
| `hacBrewPackLZ.nro` | Nintendo Switch, **beta**. See [its page](switch/README.md) |
| `hacbrewpacklz-android.apk` | Android 8 or newer, on a 64-bit phone or tablet. Open it on the phone, and allow your browser or file manager to install apps when Android asks |
| `hacbrewpacklz-linux-x64` | Linux (run `chmod +x` on it first) |
| `hacbrewpacklz-macos-arm64`, `-macos-x64` | Mac. See [details](docs/details.md#building) to run it |

## How to use it

1. Open `hacbrewpacklz-gui.exe`, or double click `hacbrewpacklz.exe`.
2. Drop your game files or folders on it. Give a game and its update together and they become one game.
3. **Analyze** shows how much each would save. Only the ones worth it stay ticked.
4. **Compress**. The new files go beside the originals, ending in `[LZ4].nsp`.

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

1. In the GUI, add the games and press **Send to Switch**, beside **Compress**. It shares every game on the list, the hidden compressed ones too, whatever's ticked. On the home screen press **S**, or run `hacbrewpacklz send "D:\Compressed"`. On Android it's under the arrow beside **Compress**. It shares only the game files and folders it's given, so a file like prod.keys is never offered to the Switch.
2. On the Switch, open [hacBrewPackLZ](switch/README.md), and the games come up on **Game files**.
3. Tick the games and press X.

Over Wi-Fi, the PC or phone and the Switch have to be on the same network, and Windows may ask to let it through the firewall. Over a USB cable, Windows needs the WinUSB or libusbK driver for the Switch, which [Zadig](https://zadig.akeo.ie) installs, the same one DBI uses. The cable is Windows only for now: from a Mac, Linux or a phone, use Wi-Fi.

## Before you install a compressed game

- **The console needs firmware 12.0.0 or newer, and sigpatches.**
- **Uninstall the game's old update first, and don't install official updates over a compressed game.** An update only works with the original game it was made for. To keep an update, compress the game and update together.
- Games that are already packed tightly can come out the same size or larger. Analyze tells you first.

## Updates

The program checks for new versions by itself, and only installs ones signed by this project. `hacbrewpacklz update` does it by hand. On Android, it downloads and checks the new version, and Android asks before installing it.

## More

- [Everything in detail](docs/details.md): how the estimate works, every option, what changes in a converted game, how it's built and tested.
- [Tests](tests/README.md)

## License

GPL-2.0. See [LICENSE](LICENSE).
