# OTA01 qualification closeout — 2026-12-10

Status: accepted within scoped qualification; hardware negative paths deferred, not passed. Development release candidate, not general production release approval.

## Scope

Replace persistent OTA download staging with private, lazily allocated RAM staging, retaining the existing authenticated native installer and rollback authority. 96 MiB tmpfs, root:root 0700, nodev/nosuid/noexec; no persistent fallback. Admission checks account for both compressed staging and sealed installer snapshot plus 128 MiB reserve. Before discovery the conservative admission threshold is 320 MiB. Insufficient memory is a typed failure, with a restart-and-retry message. Mount may remain empty until reboot. Existing legacy partials are not automatically deleted.

## Source and build provenance

- Frontend parent 19ee03732ac82208d7f2566adf21ea8b6313c151; patch SHA-256 0fe656fe65c0902ca1bf35ca9797f116e21d13efb1c664fac170ae46f4f75501.
- Plastron parent 378819acccdee7fa7547dd26b25edf8355f8f33a; patch SHA-256 20c78fba4207c2ea9414c0e703ac4bb72be30611dcf94bf533f3b10db9c5e62f.
- Frontend ARM64 1469848 bytes, SHA-256 fc968707c2e3408c034a2535e8905b4c4ee32b16f663480003ef495bb9689101.
- OTA coordinator ARM64 55280 bytes, SHA-256 bebd938b7cda595c238683123d278385b12c2ce1d9a3e218ef691996493f02b5.
- Pinned GCC 15.2.0 Buildroot SDK, public OTA, -O2, stack protector strong, Fortify 1, full RELRO, PIE and non-executable stack. Historical coordinator rebuild not byte-identical: large-file flags, Fortify imports and link order differ. Existing maximum GLIBC requirement 2.38 retained; additional GLIBC 2.28 requirement. Hardened candidate accepted for hardware qualification, not a claim of bit-for-bit historical reproducibility.
- Compared with A19, exactly two runtime files and three release metadata files replaced; no additions/removals or other metadata/content differences. Two SquashFS decoders verified replacement contents. All three images 55214080 bytes, no aligned root image growth; compressed filesystem contents +1693 bytes.

## Signed releases and hardware outcomes

| Sequence | Version | Package SHA-256 | Result |
|---|---|---|---|
| 20 | 2.2.0-ota01-ram-staging01 | ecb84a3d6829a15a219aff07b9029ce34bfa4ebc78aa5a86377a3f46364a2406 | Native installation B20, confirmed G65 |
| 21 | 2.2.0-ota01-ram-staging02 | 4ff25afdf0460fc4dfa806367e8a4636423a1125a1ce15c73e35ffc3656e87bc | Public GitHub OTA A21, confirmed G69 |
| 22 | 2.2.0-ota01-ram-staging03 | ead1604e158f8e41bea077a1023744947273e73e4ddd7a22a066a03ea986a947 | Consumer UI OTA B22, confirmed G73 |

All signatures, canonical manifests, embedded roots and padded digests verified on host. Sequences 21 and 22 published as public development qualification releases; 20 local. Native installer and protected partitions unchanged except intended inactive slot writes. B22 active, A21 authenticated previous-confirmed/restore-eligible, release floor 22, boot cb19dd25-0905-4aff-99c5-1f93d80328cb. Final B22 padded SHA-256 b726a6a3f6086c2804ac849eef6fb721d76574cff1603ddd5550ab4bd9dfdaeb; A21 5b2a5301342372b0eb063b131461eb23ea4b38c21dc26104878f94b0ad56ab5f. Canaries and SQLite integrity pass. Zero protected partition write counts after final reboot. Both OTA installations left empty staging with zero allocated blocks before reboot; no legacy partial at observed checkpoints.

A21: 36 memory samples; minimum 792508 KiB, recovered to 914028 KiB before reboot. SSH observation timed out after submission; detached installer completed, recovered without reinstall. Missing target stat applet prevented intermediate byte-size samples and interrupted first post-install check; corrected via numeric ls and mountinfo. B22: 120 observations including user interaction; minimum 785828 KiB. Owner observed approximately half prior update duration; not a matched benchmark. Background Muse active during consumer update (see Scarlet Fire Test); no separately recorded dropout verdict or instrumented audio capture.

## Remaining release qualification

Low-memory refusal and interrupted-download cleanup passed simulated host testing; actual target tests deferred to the next authorized suitable update. Do not label as hardware passes or manufacture a fourth release solely for repetition. Full unrelated A/B, Bluetooth, Activity Lock and endurance matrices not rerun. OTA02 remains next development target. No assertion of general production readiness.

## Pinned evidence

All references are commits in the private Brickby qualification evidence archive; archive and manifest independently verified in review.

- R2 host/source review: 2aa7db9fdeb60de184c4a529379139e17c791f05
- ARM64 frontend build: ddcb80cfbee0ab12e4b776a232997b23b981f648
- Hardened coordinator: 43300c4bf1c9fc009f290ef8f0eabe22c897e585
- Unsigned images: c82ac3912aa9977807e6ff33885412e1c3d9be50
- Signed packages: 195dd341c0652f63fa90b23328974ed5b228ccde
- B20: 13807857969a695135a3bb076cd7ffbbb3cc1862
- A21 initial interruption: 2d3d6799170d0a6c37281ed39ec7a16907cf2014
- A21 recovered installer: db00499f5c75d6af85edcc643bcaf0858381eb2c
- A21 confirmed: 69b0cfc9ebfe6189cc26d855f99989b251ec22fe
- B22 consumer test: 998cde5d10aabc9a304c848b60b21a8142bef8db

Credit: Latch prior resilience/OTA design and handoff; Goblin implementation and host tests; Dave owner decisions and hardware operation; Flint independent review, build and qualification orchestration, Scarlet Fire Test naming; upstream ChaOS/TortOS contributors. Scarlet Fire Test approved by Dave. Credit belongs to those who contribute.
