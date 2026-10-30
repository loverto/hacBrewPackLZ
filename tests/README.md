# Tests

These check the tool against independent implementations instead of against itself. They need Python with the `cryptography` package, the .NET SDK, `hacbrewpack.exe`, a keyset and a copy of Ryujinx.

## Setup

LibHac is the independent NCA reader. It comes out of a Ryujinx release, so nothing else needs downloading:

```
python tests\bundle_extract.py <path to Ryujinx.exe> tests\libhac LibHac
dotnet build tests\libhac_check\libhac_check.csproj -c Release
python tests\matrix.py prepare
```

By default the tests expect `..\_tools\hacbrewpacklz\hacbrewpacklz.exe`, `..\_tools\hacbrewpack\hacbrewpack.exe` and `prod.keys` beside the latter. Set `TOOL`, `HACBREWPACK`, `KEYS` and `TESTDIR` to use other paths. `TESTDIR` defaults to `tests\out`.

## Sections

```
python tests\matrix.py batch diff options edges matrix l2
```

| Section | What it proves |
|---|---|
| `batch` | Converting, merging and extracting. `make_patch_test.py` generates a base game, update and DLC in the retail layout (ticket, AES-CTR-Ex regions, indirect table), with plain and compressed variants, and no game files are needed. Merged files must match both the new source files and LibHac's own patching. Also covers updates on the wrong base, updates alone, folders, and stopping a build part way |
| `diff` | With `--nocompress`, every NCA is byte-identical to hacBrewPack's across its options. Input files stay untouched. The patched NPDM and NACP match hacBrewPack's, and NCA signature 2 verifies against the patched ACID key |
| `options` | Crypto, key generation and title options work with compression on, and bad input is rejected cleanly |
| `edges` | Empty RomFS, tiny files, all zeros, raw runs over the 64 MiB cap, Unicode names, 6000 files |
| `matrix` | Every level and block size, read back through LibHac and compared with the uncompressed hacBrewPack RomFS |
| `l2` | A 5.9 GB sparse file at 4K blocks, which is what it takes to need the second level of the BKTR tree |

Every compressed build is checked twice, by `hacbrewpacklz verify` and by LibHac.

## Limits of these tests

LibHac 0.19's `LibHac.FsSystem.CompressedStorage`, the port of Nintendo's class, is an unimplemented stub. What actually reads the data there is a simpler reader of its own, on top of a real port of `BucketTree`. So the tests prove the format, the table and the contents, but not the firmware's own cache and read-splitting code. `selftest\` exists to cover that on a console.

`host_selftest\switch.h` lets `selftest\source\main.c` run on a PC to check the test program's own logic. Dump a decompressed image with `libhac_check --dump-image`, then build with clang, passing this folder with `-I`.

`dump_nca.py` prints the decrypted header fields of an NCA for debugging.
