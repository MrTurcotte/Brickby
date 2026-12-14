# AB09e5d boot compatibility

This directory preserves the historical early boot supervisor
used by the hardware-qualified Brickby A23 installation.

It is retained for exact reconstruction of that boot environment,
not as the default implementation for new firmware development.

The historical supervisor retains legacy single-root update code
and approximately 2 MiB of additional static storage compared
with the current supervisor.

## Reconstruction

Run build-initramfs.sh inside the canonical firmware builder
with the Buildroot ARM64 SDK available under /work/output-brick/host.

The script verifies the source files, compiles and strips rdinit,
constructs a deterministic root-owned CPIO archive, compresses it,
and verifies both executable and archive checksums before
publishing the requested output file.

## Qualified identities

- rdinit:
  167598f393368d93640292de2b4e36932457c7625f6679ea819b0b0c0d271238
- initramfs.cpio.gz:
  45daf15151d72fef4748e010ed911fa10a2066ef378de5963aaac4c01a36d895
- Complete shared boot profile:
  c26b1044303e065b595e9f1228af5c84f18787db522179eb9b6f6f7454f5244f

## Provenance

Recovered from the AB09e5d qualification source snapshot and
independently rebuilt during canonical consolidation on
2026-12-11.

Original source attribution and licensing are retained.
This historical implementation follows the firmware component's
GPL-3.0-or-later licensing.

The current supervisor remains in
buildroot/package/brick-rootswitch/.

Reproducing this historical archive does not authorize signing,
installation, or a change to the updater's compatibility policy.
