# hacBrewPackLZ

Builds installable NSPs like [hacBrewPack](https://github.com/rlaphoenix/hacBrewPack), but with the RomFS section of the Program NCA **LZ4 compressed**, using the same compression layer the firmware itself decodes (`fs::CompressedStorage`, present in the NCA format since firmware 12.0.0).

The game still sees its original files. Nothing is recompressed or converted: the console's FS driver decompresses blocks transparently when they are read. This shrinks rebuilds of games that shipped with compression, which otherwise come out larger than the original.

It can also take existing game files directly, whether NSP, NSZ, XCI or XCZ: extract them, convert them to compressed NSPs in batch, repack a base game and its update into a single NSP, and tell you how small the result will be before you commit to it, with no other tools needed.

Your input files and folders are never written to. hacBrewPack patches `main.npdm` and `control.nacp` on disk; this tool patches copies in memory, so there is no backup folder.

## Download

Get a build from this repository's Releases page. Each one is a single file and needs no .NET install. Keys are not included: put your own `prod.keys` beside the program, or point at it with `-k`.

| File | For | Status |
|---|---|---|
| `hacbrewpacklz-gui.exe` | Windows x64, the windowed version | Same engine as the console program |
| `hacbrewpacklz.exe` | Windows x64 | Passes the full test suite |
| `hacbrewpacklz-linux-x64` | Linux x64, with OpenSSL installed | Output is byte-identical to the Windows build's |
| `hacbrewpacklz-macos-arm64` | Mac with Apple silicon | Not yet run on a Mac |
| `hacbrewpacklz-macos-x64` | Mac with an Intel processor | Not yet run on a Mac |

On Linux, run `chmod +x hacbrewpacklz-linux-x64` first.

The Mac builds are unsigned, and macOS won't run an unsigned program on Apple silicon. Sign your copy once, in the folder that holds it, using the file name you downloaded:

```
xattr -d com.apple.quarantine hacbrewpacklz-macos-arm64; chmod +x hacbrewpacklz-macos-arm64; codesign -s - hacbrewpacklz-macos-arm64
```

## Ways to use it

**The GUI** is `hacbrewpacklz-gui.exe`, for Windows. Drop game files or folders on it, pick them with **Add files** or **Add folder**, or use **Search a location** to look through a folder or drive and tick the ones you want. Then choose **Analyze**, **Compress** or **Extract**. **Options** has every setting there is, and the **...** menu has building from folders and checking an NSP. It follows Windows' light or dark setting and shows a long job on its taskbar button.

**The home screen** is what you get by double clicking `hacbrewpacklz.exe` or dropping files on it. It takes over the console window and stays open until you press Q. It draws itself to fit, so you can resize the window to anything without the text wrapping. Drop files on it, then press a key: **C** compress, **A** analyze, **E** extract, **O** options. On Linux and Mac, `hacbrewpacklz menu` opens it.

**The command line** works as before, for scripts and for typing commands yourself. Its output stays in the scrollback, and is plain text when sent to a file or another program.

What you choose in the GUI or on the home screen is remembered in `%APPDATA%\hacBrewPackLZ\settings.txt`. The command line only goes by what you give it.

## Knowing the size beforehand

Analyze tells you how large the finished NSP will be, without writing anything:

```
hacbrewpacklz analyze -k prod.keys "D:\My Games"
```

```
Example Game [0100000000000000]: base v0
  Now:        4.19 GB
  After:      about 1.10 GB (give or take 74.1 MB)
  In bytes:   1181116006 +/- 77698662
  Saved:      3.09 GB (74%)
  Game data:  4.16 GB compresses to 1.07 GB (26%)
```

Everything but the compressed data is worked out exactly from the headers, so without compression the figure is right to the byte. For the compressed data, a spread of regions from across the game is really compressed, with the same encoder, level and block size the real run would use. The margin is measured from how much those regions differ, and should hold 19 times out of 20.

On a USB hard drive this took about 10 seconds a title. It reads at least 512 regions, and a faster disk gets a larger sample in about 4 seconds, which narrows the margin. Five retail games against what really came out:

| Before | Estimate | Actual |
|---|---|---|
| 73.3 MB | 36.8 MB | 36.8 MB |
| 2.81 GB | 2.07 GB, give or take 85 MB | 2.14 GB |
| 3.88 GB | 1.98 GB, give or take 96 MB | 1.98 GB |
| 4.19 GB | 1.10 GB, give or take 74 MB | 1.07 GB |
| 5.75 GB | 5.57 GB, give or take 41 MB | 5.56 GB |

Hashes aren't checked while analyzing, since that would mean reading everything, so a damaged file or an update on the wrong base game only shows up when you really convert it.

A solid NSZ can only be read from front to back, so analyzing one means going through the whole file once, which takes minutes rather than seconds: 4.5 minutes for a 16 GB game and its update, which estimated 12.17 GB, give or take 567 MB, and really came to 11.94 GB. An NSZ or XCZ will often come out as "larger", too: Zstandard compresses harder than LZ4, but LZ4 is what the console's firmware reads by itself, with no installer unpacking it first.

## Converting and extracting

The easiest way is the GUI or the home screen, above. From a command line:

```
hacbrewpacklz convert -k prod.keys "Game [BASE].nsp" "Game [UPD].nsp" --verify
hacbrewpacklz convert -k prod.keys "D:\My Games" --nspdir "D:\Compressed"
hacbrewpacklz extract -k prod.keys "Game [BASE].nsp" "Game [UPD].nsp" --outdir "D:\Extracted"
```

- **What goes in:** NSP, NSZ, XCI and XCZ files, in any mix. The kind is worked out from the file itself, not its name. A base game can be an XCI and its update an NSZ, for example.
- **Batch:** folders are searched for those files, including subfolders. One failed title doesn't stop the others, and files this tool already compressed are skipped.
- **Base game and update:** given together, in any order or location, they become one title. The newest update wins. The tool works out which update belongs to which game from the files themselves, not their names.
- **DLC** is converted to its own NSP.
- **Cartridge images:** everything in an XCI's secure partition is used, so a cartridge holding a game, its update and DLC gives one NSP for the game with the update applied, and one for each DLC. A rebuilt NCA is marked as a download rather than a cartridge, so the result installs like any other NSP. Its system update partition and padding are left out, which accounts for much of the saving: a 1.86 GB dump came to 247 MB, where the same game uncompressed is 305 MB.
- **NSZ and XCZ** need no other tool and no extra steps. Both kinds of `nsz` compression work: block, and solid, which has to be read in order. A solid file needs memory for its window, up to about 256 MB as `nsz` normally writes them, or much more for one made with extreme settings. A game and its update can need each other out of order, and then the decompressed data goes to temporary files as well, in `--tempdir`, or the output folder by default: a 14.5 GB game with a 2 GB update used another 16.5 GB while it ran. Solid files are slower too: that pair took 32 minutes as solid NSZ against 23 as NSP, on a slow laptop with one USB hard drive.
- **Output** goes beside the input unless you use `--nspdir`, as `Title [TitleID][vVersion][LZ4].nsp`. The originals are never changed.
- **Extracting** writes `exefs`, `romfs`, `logo`, `control`, `htmldoc` and `legalinfo` folders, the same ones the build mode takes. With an update, you get the updated game's files.
- **Checks:** every block read from a source NSP is checked against its hash tree, and an update on the wrong base game stops with an error instead of producing a broken NSP.

What changes in a converted NSP:

- It needs no ticket: every NCA is re-encrypted with a key area, like hacBrewPack's output. It therefore needs sigpatches even where the original didn't.
- The content meta keeps the source's version and required firmware, raised to 12.0.0 when compressing.
- Game files are unchanged. `main.npdm` gets the same ACID key patch hacBrewPack applies, unless you use `--nosignncasig2`.

**Installing a repacked game:** uninstall the game's old update first, and don't install official updates over it afterwards. An official update is a patch against the original base game, so it can't apply to a repacked one.

Not supported: an update without its base game, personalized tickets (add the key to a `title.keys` file beside your keyset instead), and sections with a sparse layer.

## Usage

To build from folders, the options are the same as hacBrewPack's, so it works as a drop-in:

```
hacbrewpacklz -k prod.keys --exefsdir exefs --romfsdir romfs --logodir logo --controldir control --nspdir out --verify
```

That writes `out\<titleid>.nsp`, then re-reads it and compares every RomFS file with your `romfs` folder.

Run `hacbrewpacklz --help` for all options. The ones added to hacBrewPack's set:

| Option | Meaning |
|---|---|
| `--level N` | LZ4 level, 1 (fastest) to 12 (smallest). Default 9 |
| `--blocksize N` | Compression block: 4K, 8K, 16K, 32K or 64K. Default 64K |
| `--threads N` | Compression threads. Default all logical processors |
| `--verify` | Check the finished NSP against the source folders |
| `--nocompress` | Plain RomFS. Output NCAs are byte-identical to hacBrewPack's |
| `-o`, `--output` | Exact output path, instead of `--nspdir\<titleid>.nsp` |
| `--tempdir` | Where the temporary compressed data goes. Default the output folder |
| `--titleversion` | Title version in the content meta, in hex |
| `--requiredsystemversion` | Required firmware in the content meta, in hex. Default `30000000` (12.0.0) when compressing, otherwise 0 |

To check any NSP later, including comparing it with a folder:

```
hacbrewpacklz verify -k prod.keys game.nsp --romfsdir romfs --exefsdir exefs
```

### Requirements on the console

- **Firmware 12.0.0 or newer.** Older firmware has no compression layer, so the content meta asks for 12.0.0 by default.
- **Sigpatches**, exactly as with hacBrewPack: the NCA and ACID signatures cannot be valid without Nintendo's keys.

### Disk space and memory

While building you need room for the compressed RomFS twice: once as a temporary file and once in the NSP. Use `--tempdir` to put the temporary file on another drive. It is deleted automatically, even if the process is killed. A killed build can leave a `<titleid>.nsp.part` file, which the next build overwrites. Files are streamed, so memory use stays low whatever the size of the game. A solid NSZ or XCZ can need more of both, as described under [Converting and extracting](#converting-and-extracting).

## How it works

On a read, the firmware's layers run in this order: AES-CTR, then the IVFC hash tree, then decompression. So the section is built from the top down:

```
NCA section (AES-CTR)
└─ IVFC hash levels 0-4          hashes of the data level
└─ IVFC data level
   ├─ compressed blocks          LZ4 or raw, each aligned to 0x10
   └─ BKTR table                 16 KiB node tree over 0x18 byte entries
                                 virtual offset → physical offset, type, size
```

The FS header's `CompressionInfo` (offset 0x178) points at the table, and the virtual size is the size of the ordinary RomFS image. Limits this tool keeps to, from `fssystem::CompressedStorage`:

- A compressed block is at most 64 KiB on disk, which is why blocks are capped at 64 KiB.
- Compressed blocks start on a 0x10 boundary.
- Blocks that do not shrink are stored raw. Neighbouring raw blocks share one entry, because raw entries are random access and have no size limit.
- The all-zero entry type is not used. LZ4 handles zeros nearly as well, and it avoids an odd firmware path that requires such entries to have a non-zero physical size.

Every compressed block is decoded again and compared with its input before it is accepted, so a compressor fault cannot alter game data.

## Choosing settings

The defaults are the best trade-off in testing. Results for a 660 MB RomFS from a real game build, on a 2 core laptop:

| Settings | NSP size | Time |
|---|---|---|
| `--nocompress` (same as hacBrewPack) | 649.4 MB | 18 s |
| `--level 1` | 561.7 MB | 21 s |
| `--level 9` (default) | 549.2 MB | 25 s |
| `--level 12` | 548.7 MB | 245 s |
| `--level 9 --blocksize 32K` | 553.4 MB | 22 s |
| `--level 9 --blocksize 16K` | 558.4 MB | 21 s |

How much you save depends on the game. Assets that are already compressed (video, audio, many engine archives) cannot shrink further and are stored raw; that particular game saved 15%. Executable code came down to about 55% in testing, on a par with the reference LZ4HC encoder (within 0.2%).

Smaller blocks cost some size but mean less decoding for small reads, which could help a game that makes many tiny reads. Level 12 is rarely worth the time. Level 1 is for quick test builds.

## Other tools

`hactool` and `nstool` do not understand the compression layer and report the RomFS section as corrupt. This also happens with retail NCAs that use compression, and it does not mean the NSP is bad. LibHac based tools (`hactoolnet`, Ryujinx) read these NCAs, and so does `hacbrewpacklz verify`.

Only Application NSPs are built, as with hacBrewPack. Update and DLC NSPs are not supported.

## Test status

- **Without compression**, NCAs are byte-identical to hacBrewPack's across its options, so everything except the compression layer matches a tool known to work on hardware.
- **With compression**, every build was read back by LibHac, an independent implementation, and every file compared with its source. See [tests/README.md](tests/README.md).
- **Against retail NCAs**, a retail compressed game uses the same layout this tool writes: 64 KiB blocks, 0x10 physical alignment, merged raw runs with a physical size of -1, and a 16 KiB aligned table. The one difference is that retail restarts blocks at each file, while this tool uses a fixed grid.
- **Repacking retail games**, a base with a classic update (726 files, 6.1 GB) and a retail compressed base with a retail compressed update (2,117 files, 6.7 GB) both came out byte-identical to LibHac's own patching of the originals. The second NSP is smaller than the retail base alone: 2.14 GiB against 2.32 GiB.
- **Repacked games on a real console**: a repacked retail game has been installed and run on a console, and works (2026-10-30).
- **On a real console**, the self-test below passes (2026-10-30), so the firmware's own FS driver mounts the compression layer and returns the correct bytes for sequential, unaligned, very large and random reads. A full game has not been reported yet, and no retail compressed NCA was available to compare the layout against.
- **The home screen** has been driven in a real console window from 133 columns down to a tiny window, with a file dropped on it and a job run, and nothing wrapped or reached the edge.
- **The GUI** has been walked through window by window with a real job, the Stop button, closing part way through, and a real drag and drop. Being drawn directly on the Windows API, it isn't visible to screen readers.
- **NSZ, XCI and XCZ**: the tests generate all of them with the real Zstandard library, in every layout, and each must give the same NSP byte for byte as the NSP it came from. A real solid retail NSZ of a base game and its update was also tested: the NSP built from them was identical byte for byte to the one built from the matching NSPs, compressed and uncompressed. So was a real cartridge dump holding a game and its update: its NSP was identical to the one built from the same NCAs copied out into NSPs, and its files matched LibHac's own patching of the originals. No real XCZ or block NSZ was available to test: those were generated following how `nsz` lays them out, so please report any that won't open.
- **The Zstandard decoder** was written for this tool and checked against the real library on every kind of frame, then on thousands of deliberately damaged copies, which it must refuse or decode without crashing.
- **On Linux**, run under WSL1, the x64 build produced NCAs byte-identical to the Windows build's from the same input, and `verify` passed.
- **On Mac**, the builds have never been run. They have only been confirmed to be valid programs for their processors.

## Testing on a console

`selftest\` holds a small title that tests the compression layer on real hardware. Building it needs devkitA64 and Python:

```
selftest\build.ps1 -Keyset <prod.keys> -Tool <path to hacbrewpacklz.exe>
```

That writes `selftest\hacbrewpacklz-selftest.nsp`. Install it like any other NSP and launch "hacBrewPackLZ self-test". It reads its own compressed RomFS through the console's real FS driver, using sequential, unaligned, very large and random reads, and checks every byte against a known pattern. The screen ends with `RESULT: PASS` or `RESULT: FAIL`, and the same text is saved to `sdmc:/hacbrewpacklz_selftest.log`. A failed read shows the firmware's error code (for example `2002-xxxx`).

## Building

```
dotnet publish hacbrewpacklz.csproj -c Release -r win-x64 -o <output folder>
```

This gives one native `.exe` with no .NET dependency. It needs the .NET SDK and the Visual Studio C++ linker, and the folder holding `vswhere.exe` (`C:\Program Files (x86)\Microsoft Visual Studio\Installer`) must be on `PATH`. `dotnet build -c Release` is enough for testing and needs only the SDK.

The GUI is built the same way, for Windows only:

```
dotnet publish gui\hacbrewpacklz-gui.csproj -c Release -r win-x64 -o <output folder>
```

Native compilation can't target Linux or Mac from Windows, so those builds bundle the .NET runtime instead, which needs only the SDK. Use `-r linux-x64`, `-r osx-x64` or `-r osx-arm64`:

```
dotnet publish hacbrewpacklz.csproj -c Release -r linux-x64 -o <output folder> -p:PublishAot=false -p:SelfContained=true -p:PublishSingleFile=true -p:PublishTrimmed=true -p:EnableCompressionInSingleFile=true
```

The format details come from reading [Atmosphère](https://github.com/Atmosphere-NX/Atmosphere)'s `fssystem` sources, [Switchbrew](https://switchbrew.org/wiki/NCA) and hacBrewPack. RomFS and PFS0 layouts deliberately match hacBrewPack, whose output is known to work on hardware.

## License

GPL-2.0. See [LICENSE](LICENSE).
