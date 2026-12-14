BRICK_OTA_VERSION = local
BRICK_OTA_SITE = $(BR2_EXTERNAL_PX2_PATH)/../scripts/brick-ota
BRICK_OTA_SITE_METHOD = local
BRICK_OTA_LICENSE = GPL-3.0+
BRICK_OTA_DEPENDENCIES = libcurl openssl
define BRICK_OTA_USERS
	brick-ota 65532 brick-ota 65532 * - - - Brickby delivery worker
	brick-ota-connect 65531 brick-ota-connect 65531 * - - - Brickby delivery connector
endef

define BRICK_OTA_BUILD_CMDS
	$(TARGET_CC) $(TARGET_CFLAGS) -DOTA_PUBLIC=$(if $(filter y,$(BR2_PACKAGE_BRICK_OTA_PUBLIC)),1,0) \
		-std=c11 -Wall -Wextra $(TARGET_LDFLAGS) \
		-o $(@D)/brickby-ota $(@D)/main.c $(@D)/transport.c $(@D)/policy.c $(@D)/confinement.c \
		$(@D)/connector.c \
		-lcurl -lcrypto
endef

define BRICK_OTA_INSTALL_TARGET_CMDS
	$(INSTALL) -D -m 0755 $(@D)/brickby-ota $(TARGET_DIR)/usr/sbin/brickby-ota
endef

$(eval $(generic-package))
