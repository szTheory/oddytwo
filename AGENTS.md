# OddyTwo

OddyTwo is a Magnavox Odyssey² emulator. Keep the deterministic C17 machine
separate from host clocks, filesystems, devices, presentation and durable writes.
Preserve native API ownership, bounded input, guest-time and refusal contracts.
Qualify each regional profile and media route against named evidence.

Read [building and checking](docs/building.md) before changing tests or packages.
Keep firmware and content provenance explicit. The public Apache-2.0 source
includes an original diagnostic emitter and listing. Use their generated images
only for local and CI checks and keep those images out of release archives.
Keep BIOS, commercial game content, saves and owner-specific material out of
tracked files. Use ignored `.local/` or storage outside the checkout.

Maintainers with private planning access should read `.planning/OWNER-WORKFLOW.md`
and `.planning/AUTONOMY.md` before using OpenGSD. Follow the
[maintainer workflow](docs/maintainer-workflow.md) to save planning independently
of public commits. Public development and CI can work without planning access.
