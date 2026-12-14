################################################################################
#
# splash: display handoff from boot to the launcher
#
################################################################################

SPLASH_VERSION = $(if $(filter y,$(BR2_PACKAGE_PVR_GE8300)),1.1-brick-static,1.0)
SPLASH_SITE = $(BR2_EXTERNAL_PX2_PATH)/package/splash/src
SPLASH_SITE_METHOD = local
SPLASH_LICENSE = GPL-3.0+
SPLASH_LICENSE_FILES = LICENSE
# Brick uses the static Atomic framebuffer splash. Pixel 2 retains its animation.
ifeq ($(BR2_PACKAGE_PVR_GE8300),y)
SPLASH_DEPENDENCIES = zlib
SPLASH_SOURCE_C = splash-fb.c
SPLASH_ASSET = atomic-brick.zlib
SPLASH_LIBS = -lz
else
SPLASH_DEPENDENCIES = libdrm host-pkgconf
SPLASH_SOURCE_C = splash.c
SPLASH_ASSET = frames.bin
SPLASH_LIBS = $$($(PKG_CONFIG_HOST_BINARY) --cflags --libs libdrm) -lm
endif

define SPLASH_BUILD_CMDS
	$(TARGET_CC) $(TARGET_CFLAGS) $(TARGET_LDFLAGS) -Wall -Wextra \
		-o $(@D)/splash $(@D)/$(SPLASH_SOURCE_C) $(SPLASH_LIBS)
endef

define SPLASH_INSTALL_TARGET_CMDS
	$(if $(filter y,$(BR2_PACKAGE_PVR_GE8300)),rm -f $(TARGET_DIR)/usr/share/splash/frames.bin)
	$(INSTALL) -D -m 0755 $(@D)/splash $(TARGET_DIR)/usr/bin/splash
	$(INSTALL) -D -m 0644 $(SPLASH_PKGDIR)/$(SPLASH_ASSET) $(TARGET_DIR)/usr/share/splash/$(SPLASH_ASSET)
endef

# Both devices' inittabs start it through this, as their first line
define SPLASH_INSTALL_INIT_SYSV
	$(INSTALL) -D -m 0755 $(SPLASH_PKGDIR)/splash.init $(TARGET_DIR)/etc/init.d/splash
endef

$(eval $(generic-package))
