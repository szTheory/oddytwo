# Maintainer workflow

## Private planning

A public clone builds without credentials. Maintainers with access to the
[private planning repository](https://github.com/szTheory/oddytwo-planning) use:

```sh
tools/planning.sh setup
tools/planning.sh pull
tools/planning.sh status
tools/planning.sh save "Describe the planning checkpoint"
```

Setup mounts an independent Git checkout at ignored `.planning/` and installs
the public path checks for this clone. The URL above is the public pointer.
There is no per-source-commit pin. This keeps routine planning saves from
dirtying public status or requiring an accompanying public commit. The two
histories are independent. Cite a public source revision in private planning
when a decision or result depends on exact code.

Run OpenGSD from the source root. It still reads and writes `.planning/`.
Its commit helper skips commits with `commit_docs=false`, and milestone
tag creation is disabled. Commit implementation files directly through Git,
then use the save command at a
planning checkpoint to commit and push the private tree. A rejected push leaves
the private commit local. Reconcile diverging private branches before retrying.
CI and public scanners see only the public tree. Deliberate local recursive
scans can still see the private checkout. Scope shareable scans to tracked files
and exclude both `.planning/` and `.local/` from exports.

Keep machine-specific paths, ROM and save inventories, personal game notes,
raw reports, credentials and logs in ignored `.local/` or outside the checkout.
The public hooks block reserved paths, common binary/data extensions and
absolute home paths. They cannot recognize owner details pasted into ordinary
source or Markdown, and hooks are local and bypassable. Review staged prose and
artifact contents before publication. GitHub Actions also checks paths across
the pushed history. CI runs `tools/check-public-tree-selftest.sh` and
`tools/check-character-fixture-selftest.cmake` so each guard is shown to reject
planted failures, not just to pass.

## CI and prereleases

The full local gate is `cmake -P tools/qualify.cmake` on macOS. Pull requests
run the Linux job only, because macOS runners are shared across the account and
queue for minutes. The macOS job runs on a tag, on a weekly schedule and on
manual dispatch, and the publish job depends on it, so a release cannot ship
without it. A Linux-only pull-request pass is not evidence for macOS. Linux
runs the portable CTest cases. The macOS installed-consumer test uses a Darwin
source-read denial backend and is covered by the full gate. Neither job checks
out private planning.

Run the full local gate on the release commit before pushing a new version tag
such as `v0.1.0-alpha.1`. GitHub Release version tags are independent of OpenGSD milestone labels.
The Linux job builds the native target and libretro preview together. It tests
the relocated native development kit and the exact libretro archive before
upload. The archive check runs the extracted core and original guest generator
under pinned Linux RetroArch and inspects decoded gameplay and audio.

The release job verifies the uploaded checksums before publishing both kits.
The libretro kit includes the core, metadata, launcher files and local guest
generator. Generated images and qualification logs stay outside both
archives. Hosted macOS qualification gates publication rather than running
beside it.

Cut a prerelease at each milestone close instead of accumulating qualified
work. Change lands through a pull request; the tag run is the publication
step, so the tag is pushed only after the release commit is on `main`.

See the [Steam Deck preview setup](steam-deck.md) for the package contents
and launch routes.
