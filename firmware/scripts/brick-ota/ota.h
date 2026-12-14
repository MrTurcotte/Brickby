/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef BRICK_OTA_H
#define BRICK_OTA_H
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <sys/socket.h>
/* Standalone builds retain the development default used by existing callers. */
#ifndef OTA_PUBLIC
#define OTA_PUBLIC 0
#endif
_Static_assert(OTA_PUBLIC == 0 || OTA_PUBLIC == 1, "OTA_PUBLIC must be 0 or 1");

#define OTA_CAP (96ULL*1024*1024)
#define OTA_RESERVE (128ULL*1024*1024)
#define OTA_JSON (64U*1024)
#define OTA_HOST "api.github.com"
#define OTA_CDN "release-assets.githubusercontent.com"
#define OTA_PREFIX "/repos/MrTurcotte/brickby-releases"
#define OTA_CA "/usr/share/tortos/card/Brickby/cacert.pem"
#define OTA_WORKER_UID 65532
#define OTA_CONNECTOR_UID 65531
#define OTA_CONNECT_REQUESTS 12
/* Only a clean no-socket reply leaves the request channel reusable. */
enum ota_socket_error { OTA_SOCKET_UNAVAILABLE=-1, OTA_SOCKET_PROTOCOL=-2,
    OTA_SOCKET_TIMEOUT=-3, OTA_SOCKET_CHANNEL=-4, OTA_SOCKET_DESCRIPTOR=-5 };
enum ota_host { OTA_API=1, OTA_ASSET=2 };
struct ota_result {
    uint64_t id, size;
    char digest[65];
    int error;
};
enum ota_error { OTA_OK, OTA_METADATA, OTA_NETWORK, OTA_AUTH, OTA_TLS, OTA_STORAGE,
                 OTA_CANCELLED, OTA_RATE, OTA_ISOLATION, OTA_NO_UPDATE, OTA_ASSET_MISSING,
                 OTA_CONNECTOR_TIMEOUT, OTA_CONNECTOR_CHANNEL };
bool ota_tag(const char *);
bool ota_hex(const char *);
bool ota_public(const struct sockaddr *,socklen_t);
bool ota_redirect(const char *);
bool ota_repository(const char *,size_t);
bool ota_release(const char *,size_t,const char *,uint64_t *);
bool ota_assets(const char *,size_t,const char *,struct ota_result *,uint64_t *,size_t *);
int ota_exchange(const char *,int,bool,int,int,struct ota_result *);
int ota_confine(const char *,int,pid_t,bool);
int ota_socket_filter(int,bool);
bool ota_watch_parent(pid_t);
int ota_connector_pair(int [2]);
int ota_connector(int);
int ota_connected_socket(int,enum ota_host,int,struct sockaddr_storage *,socklen_t *);

#define OTA_RELEASE_LIMIT 80
#define OTA_RELEASE_PAGE_LIMIT 20

struct ota_release_scan {
    uint64_t floor, best_order, best_id;
    size_t count;
    uint64_t ids[OTA_RELEASE_LIMIT];
    uint64_t orders[OTA_RELEASE_LIMIT];
    char best_tag[65];
};

struct ota_discovered_release {
    uint64_t id;
    char tag[65];
    struct ota_result asset;
};

/* The caller supplies the authenticated release floor and a fresh connector.
 * Only OTA_OK returns a tag, release ID and verified asset metadata. */
int ota_discover_release(uint64_t floor, int channel, struct ota_discovered_release *result);

bool ota_release_page(const char *, size_t,
                      struct ota_release_scan *, size_t *);

#endif
