# Switch local install service · 1.5.7 r4 preview

This is an unofficial build of [MaellyPooh's hacBrewPackLZ 1.5.7](https://gitlab.com/ismaellozanoperezserrano/hacbrewpacklz/-/tree/694868b4e048dff84884ee9746e44d0d8392c41f).
The [fork's releases](https://github.com/loverto/hacBrewPackLZ/releases) are separate
from upstream. The project remains under [GPL version 2](../LICENSE); retain the
included license notices and provide the matching source when redistributing.

The optional `hbp-store` sysmodule runs the Switch compression engine in a
separate process. A compatible TorrentShopNX client handles selection, user
confirmation and progress. The service has no downloader, network listener,
updater or foreground window. The standalone app can still run by itself.

**Preview status:** tested with synthetic data on a host and cross-compiled for
Switch. This revision still needs device validation. Keep backups and original
packages. Use only content you are authorized to process. Neither building nor
testing requires game files, credentials, keys or a console.

## Compatibility and recovery

- Requires a compatible manual sysmodule launcher, system version 12 or later,
  a client in full application mode, 768 MiB of transfer memory and sufficient
  SD space. The usual Switch engine requirements still apply.
- The service package is an **ExeFS container** (`exefs.nsp`) for the manual
  sysmodule slot identified by `program_id` in [service.json](service.json).
  Do not open it as a game package or rename it to an NRO. This project supplies
  no boot flag. Check the slot for conflicts, stop both components when idle
  and back up the previous files before changing a setup.
- Only the current application can open a job. This check identifies a process;
  it does not authenticate a particular client build. Use a trusted client and
  keep it open until it receives the final reply. Cancellation is cooperative.
- The service checks the [bundle](../switch/UPDATE_HANDOFF.md), its payloads,
  the installed titles and their dependencies. Its destination is SD. Each
  replacement has a journal; a multi-title batch can finish only partly.
  A receipt is committed after readback. A lost session can leave an uncertain
  result, even if the client has regained its transfer memory.
- After an interruption, preserve the staging directory, `committing`, receipts,
  journal and any draft. Review the installed state with the client's recovery
  flow before deciding whether to retry. An unresolved record blocks another
  write. Diagnosis does not authorize a new job or replay a transaction.

## Build and test offline

From the repository root, with `devkitpro/devkita64:20260219` for Linux amd64
already available locally:

```sh
image=devkitpro/devkita64:20260219
out=$(mktemp -d)
docker run --rm --pull=never --platform linux/amd64 --network none \
  -v "$PWD:/input:ro" -v "$out:/src" -w /src "$image" \
  bash /input/store-service/build.sh .
docker run --rm --pull=never --platform linux/amd64 --network none \
  -v "$PWD:/input:ro" "$image" bash /input/store-service/test.sh
```

The first command writes `exefs.nsp`, `main.npdm` and `main` in `$out`. Use a
new empty directory for each build. The script stages only source inputs,
applies [engine.patch](engine.patch) there, builds the bundled libusbhsfs with
its GPL configuration and links the service using devkitA64 and libnx.
The patch includes the service's journal checks, worker lifetime handling,
CNMT digest updates, SD readback and progress callbacks. These changes stay out
of the standalone build. Both builds use exclusive NCZ spool creation.

The second command runs Linux host tests for the lease, bundle and update
parsers, language tables, allocator, spool collisions, progress snapshots,
compression with a RAM writer, and replacement/rollback on a simulated card.
The tests use a private copy of the engine. They cannot verify kernel IPC,
actual SD writes or launch behavior.

For the standalone NRO, use the [normal Switch build](../switch/DETAILS.md#building)
(`make -C switch -j3`). The standalone version string remains `1.5.7.1` from
the language and handoff changes. Its update source remains upstream. To edit
the Switch translations, change `i18n/switch/*.json`, then run
`python3 tools/generate_switch_i18n.py`. Pass `--check` to verify key sets,
placeholders and checked-in tables without writing.

## IPC and progress

[hbipc.h](hbipc.h) defines `hbp:job1` v1 with one session, 88-byte requests
and 208-byte replies. A `Probe` precedes one `Diagnose` or one `Start`.
`Poll` and `Cancel` must match the active request. Only a running `Poll` may
carry the optional [HBP-m01 reading](hbp_meter.h) in the otherwise unused
reply buffer. Probe notifications take precedence. An older peer can continue
using the stage alone.

`done` and `total` apply to the current step. The two package hash passes
have separate counters. `written` accumulates successful storage calls during
installation, including rewrites. It cannot establish final size, durability
or success. Only the terminal reply and verified receipt establish completion.
The bounded local boot and step logs are diagnostic aids. Keep them private.
