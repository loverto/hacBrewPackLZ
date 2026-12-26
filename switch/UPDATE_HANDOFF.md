# Switch package handoff

A producer completes the payloads in a fresh directory named with 32 lowercase
hexadecimal digits, then publishes `request.txt` last by a same-directory
rename. Use a new token for every request. Files must stay unchanged while
under review or in use. Digests detect changed bytes; trust in the producer
must come from elsewhere.

## Bundle (HBP-BUNDLE-2)

The [local service](../store-service/README.md) accepts bundles in
`sdmc:/switch/tsnx-install-staging/<token>/` through a live IPC request.
The request binds the application, token and SHA-256 of the manifest.
Creating a directory by itself does not start a job.

The manifest is ASCII, at most 65,536 bytes, with LF after every line:

1. `HBP-BUNDLE-2`
2. The base application ID in 16 lowercase hexadecimal digits.
3. One to 512 lines of `package-<index>.<extension> <bytes> <sha256>`.
   Indices start at zero and increase by one. Use `nsp`, `nsz`, `xci` or
   `xcz`, positive decimal byte counts up to 2^63 − 1, and 64 lowercase
   hexadecimal digits per digest. Separate fields with one space.

The [parser](app/hbp_bundle.hpp) accepts only those basenames. The engine
checks the actual metadata for one application. A request may contain a base,
multiple update versions and DLC. An update or DLC without a supplied base
requires an installed one. The newest selected update is the target; earlier
versions can supply dependencies. The engine rechecks payloads and versions
before installation and verifies the resulting registrations before renaming
the manifest to `request.done.txt`. Preserve the original packages.

## Standalone inbox

The standalone app uses `sdmc:/switch/hbp-update-inbox/<token>/`. Open a
request with `--hbp-update <token>` or use the review action in the overview
menu when exactly one request is pending. The app verifies the files and opens
its normal install decision. It accepts bundles and the older single-patch
format in [update_handoff.h](app/update_handoff.h).

The legacy manifest contains exactly six LF-terminated lines: `HBP-UPDATE-1`,
the base application ID, the positive decimal patch version, the positive
decimal byte count, `update.nsp` or `update.nsz`, and the whole-file SHA-256.
The patch must be newer than the installed version and fit that base.
