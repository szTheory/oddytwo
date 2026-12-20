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

## CI and releases

The canonical local gate is `cmake -P tools/qualify.cmake` on macOS. Pull
requests run the ordinary-lane configure, the portable CTest suite and the
relocated native package smoke on Ubuntu (the `PR canonical gate` job), plus
the portable CTest cases in the `Linux x86-64` job, the conventional-commit
check on the pull request title (the `pr-title` job) and the Collision Fire
route (the `fire-route` job). The full qualifier's installed-consumer
source-read denial test uses Darwin `sandbox-exec`, so the full route stays on
macOS. macOS full qualification is a release gate, a weekly check and a manual
dispatch, not a per-pull-request cost, because macOS runners are shared across
the account and queue for minutes. A Linux-only pass is not evidence for
macOS.

Every CI run finishes with the aggregate `ci-gate` job. It waits for the
Linux, PR gate, `pr-title`, `fire-route` and macOS jobs, then fails unless
each job that applies to the event succeeded. A skipped job is accepted only
where the event makes it inapplicable: `pr-title` and `fire-route` are
required on pull requests, and macOS is required on tag, schedule and manual
runs. `ci-gate` is the only required status check on `main`.

### Conventional commits

Release Please reads conventional commit messages on `main`, and a pull
request title must itself be a conventional commit: the `pr-title` job rejects
a title that is not. The accepted types are `build`, `chore`, `ci`, `deps`,
`docs`, `feat`, `fix`, `perf`, `refactor`, `revert`, `style` and `test`; a
scope in parentheses or a `!` may follow the type.

- `feat: ...` adds a feature.
- `fix: ...` fixes a bug.
- `perf: ...` and `deps: ...` reach the changelog.
- `feat!: ...`, `fix!: ...`, or a `BREAKING CHANGE:` footer, marks a breaking
  change.
- `build:`, `chore:`, `ci:`, `docs:`, `refactor:`, `revert:`, `style:` and
  `test:` are hidden from the changelog but still reach `main`.

Write the subject in the imperative mood and keep the type lowercase. Existing
history is not retrofitted; the convention starts with the first
release-automation commit.

### Release flow

`version.txt` is the single source of the release version. It holds the full
value, including any prerelease suffix such as `-alpha.1`. CMake derives the
numeric base from it for `project()`, and it generates the libretro core's
`ODDYTWO_LIBRARY_VERSION` header from the same file. Nothing else stores a
second copy of the version.

1. A push to `main` runs `.github/workflows/release-please.yml`. Release
   Please updates or opens the release pull request on
   `release-please--branches--main`, rewriting `version.txt` with the full next
   version and updating `CHANGELOG.md`.
2. Pull-request CI runs on the release pull request and produces `ci-gate`.
   The release pull request is opened with `RELEASE_PLEASE_TOKEN`, so this CI
   run happens without any extra dispatch. The owner merges the release pull
   request after `ci-gate` is green; it is not merged automatically.
3. The merge lands on `main`, which triggers Release Please again. Release
   Please creates the `vX.Y.Z` tag and a draft GitHub Release automatically.
   The release body comes from `CHANGELOG.md`; no workflow hard-codes release
   prose.
4. The tag push triggers `.github/workflows/release.yml`. It checks the tag
   against `version.txt`, the CMake project base and the generated library
   version, then gates on the exact tag's `ci-gate` and macOS full
   qualification. It builds and tests the native and libretro targets,
   packages both kits, runs the archive smoke under pinned Linux RetroArch,
   writes `SHA256SUMS`, attests all four assets and uploads them to the draft
   with `gh release upload --clobber`. It then re-downloads the draft, verifies
   the checksums, every asset's attestation and a tamper control, asserts the
   exact four-asset set, and only then publishes with
   `gh release edit --draft=false`. Publication is the final step; the release
   stays a draft while any check is outstanding.

To rebuild a release's assets, dispatch `release.yml` at the tag itself
(`gh workflow run release.yml --ref vX.Y.Z -f tag=vX.Y.Z`). The workflow ref
must be the tag because the build attestation's source digest is the workflow
ref's commit, and the milestone-close check requires that digest to equal the
tag commit; a dispatch from `main` would attest the wrong commit. A dispatch
rebuild re-drafts the release before it replaces the assets and publishes it
again only after every check passes, so a failed rebuild leaves the release
hidden instead of serving unverified assets.

`tools/check-version-consistency.sh <tag>` enforces the single source. It
fails with a named cause unless the tag equals `version.txt` exactly, the tag's
numeric base equals the CMake project version, and the generated library
version equals the tag. Its planted-failure self-test runs in CI.

Tags are `v<major>.<minor>.<patch>`. A suffix of `-alpha.*`, `-beta.*` or
`-rc.*` marks a prerelease; anything else is a stable release. Release Please
uses default versioning (`versioning: default`) with `prerelease: true`, so a
`feat:` bumps the minor version and preserves the existing prerelease suffix.
From the current `0.8.0-alpha.2` base the next tag is `v0.9.0-alpha.2`; no
`Release-As` override is needed. Release Please marks 0.x releases as
prereleases on GitHub; `release.yml` aligns the channel with the tag suffix
before it publishes.

### Milestone close

A milestone closes only when `main` CI is green and the named release is
published and verified. Prove both with the read-only close check:

```sh
tools/check-milestone-close.sh --repo szTheory/oddytwo --release v0.9.0-alpha.2
```

It proves that `main` HEAD's push run finished with a successful `ci-gate`,
that the tag commit is on `main`, that the tag's run passed `ci-gate` and the
macOS full qualification, that the release is published rather than a draft,
that it carries exactly the four expected assets, that the checksums and every
asset's attestation verify, and that a byte-flipped copy fails verification.
The same check runs from the manual `Milestone close` workflow.

The check is read-only: it never publishes, uploads, edits or deletes a
release and never pushes. Without `gh` or authentication it prints
`milestone-close: unavailable` and exits 3; it never reports success when it
cannot look. An in-progress `main` run is reported as `main-ci-in-progress`
rather than waited on. Releases published before the attestation contract
covered every asset fail the check by design; they are not retro-attested or
rewritten.

### Required secret

`RELEASE_PLEASE_TOKEN` is required. Create a fine-grained personal access
token with **Contents: read and write** and **Pull requests: read and write**
for this repository, then add it as an Actions secret. Both
`release-please.yml` and the release pull request depend on it. The workflows
fail with an explicit error when it is absent. `GITHUB_TOKEN` is not a
fallback: a release created with `GITHUB_TOKEN` does not trigger
`release.yml`, and a release pull request opened with it does not start CI.

### Branch protection

`.github/rulesets/main.json` requires a pull request and the `ci-gate` status
check on the default branch, blocks deletion and force-push, and allows squash
merges only. Apply it once as a repository administrator:

```sh
gh api --method POST repos/szTheory/oddytwo/rulesets \
  --input .github/rulesets/main.json
```

If a ruleset named `main` already exists, update it instead:

```sh
id=$(gh api repos/szTheory/oddytwo/rulesets --jq '.[] | select(.name == "main") | .id')
gh api --method PUT "repos/szTheory/oddytwo/rulesets/$id" \
  --input .github/rulesets/main.json
```

Run the full local gate before merging a release pull request. Release Please
creates and pushes the version tag; GitHub Release version tags are independent
of OpenGSD milestone labels.

The release workflow verifies both kits before upload and re-downloads the
published assets for a final checksum, archive-smoke and bundled-README check.
The libretro kit includes the core, metadata, launcher files and local guest
generator. Generated images and qualification logs stay outside both
archives. The tag CI also runs the macOS full qualification; the release pull
request's `ci-gate` result is the publication gate.

Cut a release at each milestone close instead of accumulating qualified work.
Change lands through a pull request; the release pull request and its
`ci-gate` result are the publication gate. See the [Steam Deck preview
setup](steam-deck.md) for the package contents and launch routes.
