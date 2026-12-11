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
The public hooks block reserved paths and common binary/data extensions. They
cannot recognize owner details pasted into ordinary source or Markdown, and
hooks are local and bypassable. Review staged prose and artifact contents
before publication. GitHub Actions also checks paths across the pushed history.

## CI and prereleases

The full local gate is `cmake -P tools/qualify.cmake` on macOS. GitHub Actions
runs the same gate on macOS. Linux runs the portable CTest cases. The macOS
installed-consumer test uses a Darwin source-read denial backend and is covered
by the full gate. Neither job checks out private planning.

Run the full local gate on the release commit before pushing a new version tag
such as `v0.1.0-alpha.1`. The release job waits for the Linux tests and ships
the tested Linux x86-64 native library, public headers, CMake package
metadata, license and a checksum. The Linux job extracts the archive and runs
the installed consumer against it before publishing. Hosted macOS qualification
runs independently so its runner queue does not block the Linux release. GitHub Release version tags are independent
of OpenGSD milestone labels. Generated diagnostic images and qualification logs
stay out of shipped archives. The native development kit cannot be loaded
as a RetroArch core. A future core package needs a Linux x86-64 libretro shared
library and core info file, plus an ES-DE launch configuration.
