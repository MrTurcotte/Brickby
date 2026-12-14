# Brickby distributed palettes

Four Digby and five TechDweeb palettes (included with permission).
All nine originals are checked by SHA256SUMS and required in Brick payloads.
The payload is the read-only seed, not the user's active palette directory.

PAL01 provisions `/mnt/SDCARD/Brickby/palettes/` once, including on the
first boot of an upgraded installation without a provisioning marker.
Existing visible files win; hidden legacy palettes are copied, not removed.
Differing filename collisions receive a ` (previous-N)` suffix.
Once provisioning succeeds, deleted palettes do not reappear after updates.
