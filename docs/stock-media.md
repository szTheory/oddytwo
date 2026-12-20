# Stock owner media

This document is the owner-media contract for the stock NTSC Odyssey² route.
The stock BIOS, the 8244 character generator and the commercial cartridge are
protected, owner-supplied assets. They never enter tracked files, fixtures,
logs, test data or release archives. They live only in the ignored `.local/`
tree or in storage outside the checkout.

## Layout

Place the owner media under `.local/stock/` in the working tree. The directory
is ignored by Git; only this contract and its one-way digests are tracked.

| File | Extent | Role | Stock span |
|---|---:|---|---|
| `o2rom.bin` | 1,024 bytes | NTSC BIOS | firmware/shim span, route `ODDYTWO_ROUTE_STOCK_NTSC_BIOS` (8) |
| `charset_i8244.bin` | 512 bytes | 8244 character generator | character-table span, route `ODDYTWO_ROUTE_STOCK_CHARACTER_TABLE` (10) |
| `o2_30.bin` | 2,048 bytes | UFO! cartridge | cartridge span, route `ODDYTWO_ROUTE_STOCK_CARTRIDGE` (9) |

An optional `.local/stock/SHA256SUMS` records the owner-computed digests in the
conventional `<sha256>  <filename>` form, for example:

```text
<64 lowercase hex characters>  o2rom.bin
<64 lowercase hex characters>  charset_i8244.bin
<64 lowercase hex characters>  o2_30.bin
```

The digest file is owner-local. The tracked contract records only one-way
digests; it never records media bytes.

## Admission and refusal

The stock tuple is admitted only through `oddytwo_machine_create_stock` and
`oddytwo_machine_replace_routes_stock`, which require an `oddytwo_stock_media`
descriptor with one expected SHA-256 per span. The profile is
`ODDYTWO_PROFILE_STOCK_NTSC_8244` (3). Admission checks the tuple and board,
then the exact span sizes and labels, and only then recomputes each span's
SHA-256. A span is never hashed or copied before its exact size and label checks
pass.

| Refusal class | Status |
|---|---|
| Wrong size, null exact-size span, or malformed label | `INVALID_MEDIA` |
| Recomputed digest differs from the descriptor | `DIGEST_MISMATCH` |
| Mixed, unknown or unsupported-board tuple | `UNSUPPORTED` |

A refusal publishes no machine and leaves any live machine byte-identical. The
installed `media_contract` CTest proves the matrix with original emitted bytes
only; it computes the fixture digests independently in CMake so the in-tree
SHA-256 cannot confirm itself.

## Known digests

The following values are secondary-source cross-checks recorded in the v0.9
milestone research. The owner must recompute them from the actual supplied
files and confirm the exact revisions before they are used as admission values.

| Asset | SHA-256 | Status |
|---|---|---|
| NTSC BIOS | `cb0c5d9ed64f7c1d8870333451832638885b9aa3d7013f0c05fd2a20a5e5bfef` | Confirmed against the owner file (2026-12-20) |
| 8244 charset | `3952929c03d3138fe5eaa7d1767a587aeccc5bafa4b1e2633b0877c439167a25` | Secondary source; recompute when the file is staged |
| UFO! cartridge | `cb5a1ab5d81b337dc267ab63ded433d5963a4285c4e90c114658aa79e82bd056` | Owner-computed (2026-12-20) |

Publishing a one-way SHA-256 does not disclose the media. The values identify
content; they do not reproduce it.

## Phase boundary

The owner-media contract and the synthetic `media_contract` proof are in scope
now. The commercial UFO!/Satellite Attack census and any stock boot evidence
require the real files in `.local/stock/` and are deferred. The commercial
census is not run in Phase 19 and is never reported as passed. LSB-first
sprites and an asserted VBlank IRQ are Phase 20 work driven by the census.
