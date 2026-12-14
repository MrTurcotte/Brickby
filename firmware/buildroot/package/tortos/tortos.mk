################################################################################
#
# tortos: the launcher and Muse, from the TortOS repository
#
################################################################################

# Invalidate Brick build stamps from the shared-card payload.
TORTOS_VERSION = $(if $(BR2_PACKAGE_PVR_GE8300),local-brick-native-app-v1,local)
TORTOS_SITE = $(if $(and $(BR2_PACKAGE_BRICK_ROOTSWITCH),$(BRICK_RELEASE_INPUTS)),$(BRICK_RELEASE_INPUTS)/tortos,/tortos)
TORTOS_SITE_METHOD = local
# The launcher and Diatom ship together in the application payload.
TORTOS_DEPENDENCIES = sdl2 sdl2_image sdl2_ttf ffmpeg sqlite alsa-lib zlib diatom
# libdbus for btplayer, built only for the Brick (below)
TORTOS_DEPENDENCIES += $(if $(BR2_PACKAGE_PVR_GE8300),dbus splash)
TORTOS_LICENSE = GPL-3.0+
TORTOS_LICENSE_FILES = LICENSE THIRD-PARTY-LICENSES.md
# Its source is public (github.com/ericreinsmidt/TortOS), so legal-info names
# it rather than packing up the copy below, which is a working tree's
TORTOS_REDISTRIBUTE = NO

# The source is copied from a working tree, so what git ignores stays behind:
# build products (a Brick build among them), vendor/, the ScreenScraper pair's
# file, notes. Then the worktrees, and AUDIOBOOKS/, staging material that is
# untracked but not ignored.
TORTOS_OVERRIDE_SRCDIR_RSYNC_EXCLUSIONS = \
	--filter=:-_.gitignore --exclude=/.claude --exclude=/AUDIOBOOKS

# TortOS's own cross build (mk/cross.mk), pointed at this system's compiler
# and libraries, with the device's own file (src/device/, picked below). The
# generated ScreenScraper header first, on its own: the elf needs it and has
# no rule to make it.
#
# Into build-<device>/, never build/: the source used to be copied in whole,
# ignored files and all, so a Brick build sitting in the worktree's build/
# came along and make took its muse as up to date. The Brick's binary shipped
# as the Pixel's, caught 2026-10-01 by its size. The copy leaves build/ behind
# now (above), and a directory of its own makes sure of it.
# Select the Brick device file when building with the Brick's GPU libraries.
TORTOS_DEVICE = $(if $(BR2_PACKAGE_PVR_GE8300),brick,pixel2)
TORTOS_BUILD_DIR = $(if $(filter brick,$(TORTOS_DEVICE)),build-brick-no-dev-creds,build-pixel2)
ifeq ($(TORTOS_DEVICE),brick)
ifeq ($(BR2_PACKAGE_BRICK_ROOTSWITCH)$(BR2_PACKAGE_BRICK_OTA),yy)
TORTOS_NATIVE_OTA_PUBLIC = $(if $(filter y,$(BR2_PACKAGE_BRICK_OTA_PUBLIC)),1,0)
TORTOS_NATIVE_UPDATER_ARGS = BRICK_NATIVE_UPDATER=1 BRICK_NATIVE_OTA_PUBLIC=$(TORTOS_NATIVE_OTA_PUBLIC)
# This is the qualified native compile-time identity, independent of the
# installed package VERSION and the generic launcher version.
TORTOS_NATIVE_COHORT_VERSION = $(or $(strip $(file <$(TORTOS_PKGDIR)/native/cohort-version)),$(error Missing native Brickby cohort-version))
TORTOS_BUILD_DIR = build-brick-native-ota-$(TORTOS_NATIVE_OTA_PUBLIC)-$(TORTOS_NATIVE_COHORT_VERSION)
endif
TORTOS_OVERRIDE_SRCDIR_RSYNC_EXCLUSIONS += \
	--exclude=/.screenscraper.env --exclude=/build-brick --exclude=/build-brick-no-dev-creds --exclude=/build-brick-native-ota-*
endif
#
# The ScreenScraper pair comes from the file the Makefile mounts, read here
# in the shell so neither value is written into a command line make prints.
TORTOS_SS_ENV = /tortos-ss.env
TORTOS_VENDOR_DIR = $(if $(and $(BR2_PACKAGE_BRICK_ROOTSWITCH),$(BRICK_RELEASE_INPUTS)),$(BRICK_RELEASE_INPUTS)/vendor,/tortos-vendor)
#
# Read the generic version for the payload and non-native frontend builds.
TORTOS_VERSION_NUMBER = $$(sed -n 's/^VERSION ?= //p' $(@D)/Makefile)
TORTOS_COMPILE_VERSION = $(if $(TORTOS_NATIVE_UPDATER_ARGS),$(TORTOS_NATIVE_COHORT_VERSION),$(TORTOS_VERSION_NUMBER))
ifeq ($(TORTOS_DEVICE),brick)
TORTOS_CREDENTIAL_ARGS = SS_DEVID= SS_DEVPASS=
define TORTOS_GENERATE_CREDS
	$(TARGET_MAKE_ENV) $(MAKE) -C $(@D) -f mk/cross.mk BUILD=$(TORTOS_BUILD_DIR) $(TORTOS_CREDENTIAL_ARGS) creds
endef
else
define TORTOS_GENERATE_CREDS
	SS_DEVID="$$(sed -n 's/^SS_DEVID=//p' $(TORTOS_SS_ENV) 2>/dev/null | head -1)" \
	SS_DEVPASS="$$(sed -n 's/^SS_DEVPASS=//p' $(TORTOS_SS_ENV) 2>/dev/null | head -1)" \
		$(TARGET_MAKE_ENV) $(MAKE) -C $(@D) -f mk/cross.mk BUILD=$(TORTOS_BUILD_DIR) creds
endef
endif
define TORTOS_BUILD_CMDS
	$(TORTOS_GENERATE_CREDS)
	$(TARGET_MAKE_ENV) $(MAKE) -C $(@D) -f mk/cross.mk \
		$(TORTOS_CREDENTIAL_ARGS) $(TORTOS_NATIVE_UPDATER_ARGS) \
		CC="$(TARGET_CC)" SYSROOT="$(STAGING_DIR)" DEVICE=$(TORTOS_DEVICE) \
		BUILD=$(TORTOS_BUILD_DIR) VERSION="$(TORTOS_COMPILE_VERSION)" \
		$(TORTOS_BUILD_DIR)/tortos.elf $(TORTOS_BUILD_DIR)/muse $(TORTOS_EXTRA)
endef
#
# And on the Brick, the one with Bluetooth, btplayer (tools/btplayer.c): a
# headset's play, pause, next and previous for Muse, and its own volume,
# run from the active root by /etc/init.d/bluetooth
ifeq ($(TORTOS_DEVICE),brick)
TORTOS_EXTRA = $(TORTOS_BUILD_DIR)/btplayer
endif

# Reuse the upstream payload layout. Brick runs it in place from its root.
# Pixel 2 uses it to provision the card with its existing version policy.
TORTOS_CARD = $(TARGET_DIR)/usr/share/tortos/card
ifeq ($(TORTOS_DEVICE),brick)
# Apply the native frontend adaptation only to Buildroot's private local
# source copy. The host source and the Pixel package keep their card paths.
TORTOS_NATIVE_PATCH = $(TORTOS_PKGDIR)/native/brick-native-app.patch
# Buildroot uses rsync -u for local packages. Refresh the files named in our
# patch first, including when the previous patched copies are newer.
define TORTOS_REFRESH_BRICK_NATIVE_SOURCES
	sed -n 's|^--- a/||p' "$(TORTOS_NATIVE_PATCH)" | \
		rsync -ac --files-from=- "$(call qstrip,$(SRCDIR))/" "$(@D)/"
endef
define TORTOS_PATCH_BRICK_NATIVE_APP
	patch --batch --forward -d "$(@D)" -p1 < "$(TORTOS_NATIVE_PATCH)"
	patch -F0 --batch --forward -d "$(@D)" -p1 < "$(TORTOS_PKGDIR)/native/boot-history-readiness.patch"
	$(INSTALL) -m 0644 "$(TORTOS_PKGDIR)/native/boot_history.c" "$(@D)/src/boot_history.c"
	$(INSTALL) -m 0644 "$(TORTOS_PKGDIR)/native/boot_history.h" "$(@D)/src/boot_history.h"
endef
TORTOS_PRE_RSYNC_HOOKS += TORTOS_REFRESH_BRICK_NATIVE_SOURCES
TORTOS_POST_RSYNC_HOOKS += TORTOS_PATCH_BRICK_NATIVE_APP

# The same payload layout now runs from the immutable root on Brick.
# Remove the former updater from an incremental target tree.
define TORTOS_INSTALL_TARGET_CMDS
	rm -f $(TARGET_DIR)/usr/sbin/tortos-update
	DEVICE=brick OUT=$(TORTOS_CARD) VERSION="$(TORTOS_VERSION_NUMBER)" \
		TORTOS_ELF=$(@D)/$(TORTOS_BUILD_DIR)/brickby.elf \
		MUSE_ELF=$(@D)/$(TORTOS_BUILD_DIR)/muse \
		BTPLAYER_ELF=$(@D)/$(TORTOS_BUILD_DIR)/btplayer \
		DIATOM_ELF=$(DIATOM_DIR)/build/brick/diatom \
		VENDOR_DIR=$(TORTOS_VENDOR_DIR) \
		sh $(@D)/mk/payload.sh
endef
else
define TORTOS_INSTALL_TARGET_CMDS
	rm -f $(TARGET_DIR)/usr/sbin/tortos-update
	DEVICE=pixel2 OUT=$(TORTOS_CARD) VERSION="$(TORTOS_VERSION_NUMBER)" \
		TORTOS_ELF=$(@D)/$(TORTOS_BUILD_DIR)/tortos.elf \
		MUSE_ELF=$(@D)/$(TORTOS_BUILD_DIR)/muse \
		DIATOM_ELF=$(DIATOM_DIR)/build/pixel2/diatom \
		VENDOR_DIR=$(TORTOS_VENDOR_DIR) \
		sh $(@D)/mk/payload.sh
endef
endif

# Its start and stop, the same on both devices: copied onto the card from the
# image when the card has no TortOS or an older one, launch.sh run, and at
# shutdown TortOS stopped ahead of everything else (tortos.init)
ifneq ($(TORTOS_DEVICE),brick)
define TORTOS_INSTALL_INIT_SYSV
	$(INSTALL) -D -m 0755 $(TORTOS_PKGDIR)/tortos.init $(TARGET_DIR)/etc/init.d/tortos
endef
endif

$(eval $(generic-package))
