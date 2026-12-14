# OTA02 qualification closeout - 2026-12-11

Status: owner accepted for scoped closeout. Development qualification only; no general production release approval. Live progress rendering during an actual OTA operation remains outstanding.

## Scope

System Updates now displays progress local to a measurable phase. Download uses MiB or exact bytes near completion; slot write and readback use truncated percentages. No bar for unmeasured phases, cancellation pending, zero total or invalid counters. The existing page buffer is reused. No changes to installer, coordinator, protocol, authority, audio or Plastron runtime source. No new allocations or dependencies.

## Source and build provenance

- Frontend parent `ff2dd901a5fe5cb485152088c7a4702f03f213f5`, tree `3316c0f37047c83dfc39c7503d6483d4d7501763`.
- Reviewed patch SHA-256 `9973e6985d9b672c219bda983b3a58ce2f70e11dbaacf2137230c531549d4c85`; exactly `src/brick_native/updates_menu.c` and `tools/updates-menu-check.c` modified.
- Plastron runtime parent `319ee04422a58c7d7d2c7e979936553b7decf8ed`, tree `b07973d3911673de6152c4a7d04d00e98b5507e5`. This closeout adds documentation only to Plastron.
- Focused strict and ASan/UBSan host checks passed in public/private modes (32 test-group passes across the four runs). Host menu object text +453 bytes; data and BSS unchanged.
- Pinned GCC 15.2.0 Buildroot SDK, offline image `sha256:ceab9d0e5f022f9544e6638eb9725bf05083d0c92523e5ce452e59e964c870ad`, SDK volume `brick-ab09e5d-zK9r48yN`. Baseline frontend rebuild byte-identical to extracted B22 executable: `fc968707c2e3408c034a2535e8905b4c4ee32b16f663480003ef495bb9689101`.
- Candidate ARM64 executable `23d021d1c8dcc1d3e517f18650f32bc15b08d072adb62a65466b37b246fcdb63`. Both executables 1469848 bytes; aggregate text 1435979 -> 1436379 (+400); data 27552; BSS 9344520, both unchanged. No changed imports, shared-library dependencies or version requirements; 73 pre-existing compiler warnings unchanged. This is a focused build/ABI comparison, not a full unrelated regression suite.
- Coordinator unchanged: `bebd938b7cda595c238683123d278385b12c2ce1d9a3e218ef691996493f02b5`.
- A23 root 55214080 bytes (same aligned size as B22), SHA-256 `1a3794f1a79fee707d65a148f18c3f0f36c5384ac0d6f5593191a36476ee04e0`. LZ4 HC, 131072-byte blocks, 1879 inodes, 122 fragments. Exactly four file replacements (frontend, version, payload ID, update policy); other content and metadata unchanged in reviewed audit. Second decoder verified replacements and coordinator.

## Signed development release

- Sequence 23: `r0000000023-ota02-phase-progress01`, version `2.2.0-ota02-phase-progress01`, hardware `brick-ab-v1`, development key `ab105-dev`, state compatibility `ab105-dev-v1`.
- Payload ID `3a1ed044b1f24d444252e0da4e3f9ffaf3844fe91217e8865a0cf8b809871d4c`.
- Package 54666253 bytes; SHA-256 `4727d1aaf622368fd53044fc8b2150c809f494a518c1247a0684484b616c6354`. Local signing qualification and public development release readback recorded. Release ID 477725392, asset ID 863911501.
- Sequence 23 is allocated and must not be reused. No additional sequence created for visual testing.

## Consumer installation and recovery

Started on B22 known-good, A21 previous-confirmed, G73 floor 22. Dave confirmed correct release offered and successful staging. Initial owner receipt `consumer_ui_staged=no` was caused by a typo (`ues`); owner explicitly corrected it in conversation. Original observation runner hung with stopped SSH, consistent with terminal stdin/job control; timeout lacked forced kill. Owner restarted before G74 audit. Recovery runner validated input, redirected probe stdin and used bounded forced termination. No reinstall or additional reboot required for recovery.

G76 success-pending verified before normal Continue; G77 stable verified after acknowledgement in same boot `d0e7158a-ccc3-45e9-97a9-704e3613b6d0`. A23 active known-good, B22 previous-confirmed and authenticated restore-eligible, floor 23. A23 padded root SHA-256 `cb980ef7d9ddc0b9056bc5b9331609a391998545937a7ce6cb7a4696c18a337a`; B22 `b726a6a3f6086c2804ac849eef6fb721d76574cff1603ddd5550ab4bd9dfdaeb`. Both roots, boot partition, installer, coordinator, running executable identity and protected B records verified. Both persistence canaries and boot-history SQLite integrity passed. Zero p1/p2/p3 write counters in post-reboot snapshots; legacy partial absent at observed checkpoints. This is not proof of pre-reboot counters or staging cleanup.

## Visual qualification V01

Native host screenshot fixture, exact reviewed menu patch, production screen builder and renderer, synthetic updater stub refusing actual updater operations. No Plastron hardware overlay. 15/15 fixture frames generated, PNG integrity and automated row/label/bar assertions passed, default theme, 1024x768. Contact sheet visually reviewed and owner accepted 2026-12-11: "I agree. I like the visual style."

Minor presentation issues retained for planned UI polish: graphical rounding can fill the last pixel while label remains incomplete (99% or exact incomplete bytes); when no live action remains the installed-version row appears highlighted; long development version clipped in the static frame. Panel changes height between measured/unmeasured phases; assess motion during actual OTA. No changes to accepted source to address these in this closeout.

## Outstanding qualification and release constraints

- A23 installation was initiated by B22 UI, not A23 UI. Observe actual OTA02 progress from A23 during the next necessary authorized update, including phase transitions and the numerical denominators. Host fixture is not a physical display or live coordinator test.
- G74 pre-reboot transaction/counters, sampler and RAM staging cleanup not independently observed. Do not record as passed; recover the missing observation on a future suitable update.
- OTA01 low-memory refusal and interrupted-download cleanup remain deferred hardware cases. Scarlet Fire audible continuity not tested for A23. Full unrelated A/B, Activity Lock, Bluetooth and endurance regressions not repeated.
- Separate resilience and save-recovery workstreams remain reserved to their owners. Release readiness, redistribution and corresponding-source obligations remain separate gates. Soft RC deadline is not production approval.

## Pinned evidence

All commit references below are in `the private Brickby qualification evidence archive`.

- Host/source R2: `b6f6e492f1972ebe708ad2fd983a129dab6abaa8`.
- ARM64 R1 preflight typo: `72db0c34f044742fb32158d80dd9227b8ed496e2` (failed, superseded).
- ARM64 R2: `57db99b226d18eaa891433ac8fe5b45ebf41354c`.
- Unsigned A23: `8b19d81733aacd366e01f88b631d0a7d10df7240`.
- Signing: `08facdcaba40cf69dacf598e0ee5e0c17ee50bb6`.
- H01 recovery and original baseline/publication receipts: `9551f087f46d08215ce575224af4b7efd1b58b7b`; archive SHA-256 `885c29e18a1d17ebcc9e0161fd89fa9af8fbe78140c576efed42e04736763735`, all 15 manifest entries verified.
- V01: `63ebc4b3aca12f02caccd145f34d9f4f28f0dd4c`; archive SHA-256 `68d378f186710eea926db79031ae82aa4f42e8c786924791d9eb12cbb9294b34`, all 14 manifest entries verified. Original PNG hashes in packet; owner supplied contact sheet separately in chat.

Credit: Dave, owner decisions, visual acceptance and hardware operation; Goblin, earlier OTA design and implementation work; Flint, prior OTA qualification and handoff; Latch, resilience and OTA design foundations; Rivet, OTA02 implementation, focused review, qualification orchestration and closeout; upstream ChaOS/TortOS contributors. Credit belongs to those who contribute.

## Closeout source identity

Frontend commit `1196e5348f7b0804f2fd1252759f68b32b18b4f4`, tree `f0c9daf2c82ce0131322cb3cedb96dc42831bd36`.
