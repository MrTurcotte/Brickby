################################################################################
#
# brick-update
#
################################################################################

BRICK_UPDATE_VERSION = local
BRICK_UPDATE_SITE = $(BR2_EXTERNAL_PX2_PATH)/../scripts/brick-update
BRICK_UPDATE_SITE_METHOD = local
BRICK_UPDATE_LICENSE = GPL-3.0+
BRICK_UPDATE_DEPENDENCIES = openssl zlib
BRICK_UPDATE_STATE_HEADERS = $(BR2_EXTERNAL_PX2_PATH)/package/brick-rootswitch/src

define BRICK_UPDATE_BUILD_CMDS
	$(TARGET_CC) $(TARGET_CFLAGS) -Wall -Wextra -I$(BRICK_UPDATE_STATE_HEADERS) \
		$(TARGET_LDFLAGS) -o $(@D)/brickby-update \
		$(@D)/package.c $(@D)/install.c $(@D)/native.c -lcrypto -lz
endef

define BRICK_UPDATE_INSTALL_TARGET_CMDS
	$(INSTALL) -D -m 0755 $(@D)/brickby-update $(TARGET_DIR)/usr/sbin/brickby-update
endef

$(eval $(generic-package))
