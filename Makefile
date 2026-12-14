# Brickby: canonical host entry points. No implicit signing or device writes.
.DEFAULT_GOAL := help
MGBA_IMAGE ?= brickby-mgba-builder:bullseye-20260901
MGBA_OUTPUT ?= $(CURDIR)/out/mgba
VENDOR_OUTPUT ?= $(CURDIR)/out/vendor
.PHONY: help mgba-builder mgba vendor
help:
	@printf '%s\n' 'make mgba-builder  Build the pinned mGBA toolchain image' \
	  'make mgba          Compile custom mGBA from committed source into a new output directory' \
	  'make vendor        Stage hash-checked cores using the custom mGBA output' \
	  'make firmware-plan   Show the firmware build commands without executing them' \
	  'make firmware-kernel Build kernel in the canonical volume' \
	  'make firmware-image  Build an unsigned development image (no deployment)' \
	  'make shelf-art       Render the three native shelf asset sets' \
	  'make check-shelf-art Verify deterministic native shelf art' \
	  'See docs/build.md for canonical commands and qualification boundaries.'
mgba-builder:
	docker build -f frontend/mk/mgba-bridge.Dockerfile -t "$(MGBA_IMAGE)" frontend/mk
mgba:
	bash tools/build-mgba.sh "$(MGBA_IMAGE)" "$(MGBA_OUTPUT)"
vendor:
	bash tools/stage-vendor.sh "$(MGBA_OUTPUT)" "$(VENDOR_OUTPUT)"

# Canonical firmware work is isolated from historical Docker volumes.
FIRMWARE_VOLUME ?= brickby-canonical-work
FIRMWARE_IMAGE ?= brickby-firmware-builder:dev
BRICK_GPU ?= $(HOME)/brick-runtime/gpu-ddk-1.11
BRICK_XR829 ?= $(HOME)/brick-runtime/xr829
FIRMWARE_ARGS = VOLUME="$(FIRMWARE_VOLUME)" IMAGE="$(FIRMWARE_IMAGE)" \
    BRICK_KERNEL_IMAGE=brickby-kernel-builder:dev BRICKBY_MONOREPO="$(CURDIR)" \
    TORTOS_SRC="$(CURDIR)/frontend" DIATOM_SRC="$(CURDIR)/emulator" \
    TORTOS_VENDOR="$(VENDOR_OUTPUT)" BRICK_GPU="$(BRICK_GPU)" BRICK_XR829="$(BRICK_XR829)"
.PHONY: firmware-plan firmware-kernel firmware-image shelf-art check-shelf-art
shelf-art:
	python3 -B branding/shelf-art.py
check-shelf-art:
	python3 -B branding/shelf-art.py --check
	python3 -B branding/tests/check-inherited-artwork.py frontend/res/cards
firmware-plan:
	$(MAKE) -C firmware -n brick $(FIRMWARE_ARGS)
firmware-kernel:
	bash tools/check-firmware-inputs.sh source
	$(MAKE) -C firmware builder $(FIRMWARE_ARGS)
	$(MAKE) -C firmware brick-kernel $(FIRMWARE_ARGS)
firmware-image: check-shelf-art
	bash tools/check-firmware-inputs.sh source
	bash tools/check-firmware-inputs.sh vendor "$(VENDOR_OUTPUT)"
	$(MAKE) -C firmware brick $(FIRMWARE_ARGS)
