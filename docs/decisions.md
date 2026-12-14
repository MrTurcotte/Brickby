# Brickby project decisions

This register records settled owner decisions separately from audit findings.
Successor collaborators should consult it before reopening a prior decision.

## ADR-001: PowerVR and XR829 distribution

- Status: accepted by the project owner, Dave; reaffirmed 2026-12-11.
- Scope: the exact existing PowerVR GE8300 DDK 1.11@5516664 and XR829
  inputs identified by docs/dependencies/*.sha256, for Brickby firmware.
- Decision: continue distribution under the existing owner-accepted risk.
  Do not repeatedly raise the same uncertainty as a new publication blocker.
- Rationale: established availability and use in the TrimUI Brick custom
  firmware ecosystem, manufacturer availability, and previous public Brickby
  OTA distribution including A23.
- Boundary: this decision is risk acceptance, not evidence of an explicit
  redistribution licence. Preserve upstream notices, external-input checksums
  and existing Buildroot legal-info exclusions. Do not infer permission for
  new files, other proprietary assets or unrelated distribution scopes.
- Reopen only on materially new evidence, changed terms, a rights-holder
  objection, or a changed distribution scope.

This decision does not waive corresponding-source obligations for other
components, credential/privacy review, or hardware release qualification.
