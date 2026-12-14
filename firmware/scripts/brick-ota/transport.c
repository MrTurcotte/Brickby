/* SPDX-License-Identifier: GPL-3.0-or-later */
#define _GNU_SOURCE
#include "ota.h"
#include <arpa/inet.h>
#include <curl/curl.h>
#include <errno.h>
#include <inttypes.h>
#include <poll.h>
#include <signal.h>
#include <stdio.h>
#include <string.h>
#include <strings.h>
#include <time.h>
#include <unistd.h>

static const char api[] = "https://" OTA_HOST OTA_PREFIX;
enum { META_TIMEOUT_MS = 30000,
       RELEASE_REQUEST_LIMIT = OTA_RELEASE_LIMIT / OTA_RELEASE_PAGE_LIMIT + 1,
       ASSET_PAGE_SIZE = 20, ASSET_REQUEST_LIMIT = 4 };
_Static_assert(1 + RELEASE_REQUEST_LIMIT + 1 + ASSET_REQUEST_LIMIT <= OTA_CONNECT_REQUESTS,
               "release discovery exceeds the connector request budget");

struct response {
    char body[OTA_JSON],location[4097];
    size_t headers;
    uint64_t used, cap, length, ignored;
    bool length_seen, next, link_seen, encoding, rate, bad;
    bool strict_links;
    int code, fd;
};

static uint64_t millis(void)
{
    struct timespec t;
    if(clock_gettime(CLOCK_MONOTONIC,&t)<0) return 0;
    return (uint64_t)t.tv_sec*1000+(unsigned)t.tv_nsec/1000000;
}

#if !OTA_PUBLIC
static int credential(char token[257])
{
    uint64_t start=millis();
    for(unsigned i=0;i<257;i++) {
        uint64_t now=millis();
        if(!start || now<start || now-start>=15000) return 0;
        struct pollfd p={STDIN_FILENO,POLLIN,0};
        if(poll(&p,1,(int)(15000-(now-start)))<=0) return 0;
        char c;
        if(read(STDIN_FILENO,&c,1)!=1) return 0;
        if(c=='\n') {
            token[i]=0;
            return i>11 && !strncmp(token,"github_pat_",11);
        }
        if(i==256 || !c || !strchr("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_",c)) return 0;
        token[i]=c;
    }
    return 0;
}

#endif

struct authorization {
    const char *header;
#if !OTA_PUBLIC
    char storage[280];
#endif
};

static bool prepare_authorization(struct authorization *auth)
{
#if OTA_PUBLIC
    auth->header = NULL;
    return true;
#else
    char token[257] = {0};
    bool valid = credential(token);
    if (valid) {
        close(STDIN_FILENO);
        snprintf(auth->storage, sizeof auth->storage, "Authorization: Bearer %s", token);
        auth->header = auth->storage;
    }
    explicit_bzero(token, sizeof token);
    return valid;
#endif
}

static bool numeric(const char *s,uint64_t *n)
{
    if(!*s) return false;
    *n=0;
    for(;*s;s++) {
        unsigned v=(unsigned char)*s-'0';
        if(v>9 || *n>(UINT64_MAX-v)/10) return false;
        *n=*n*10+v;
    }
    return true;
}

/* GitHub list links supply relation hints. Targets stay opaque. */
static bool list_links(const char *s, bool *next)
{
    enum { FIRST, PREV, NEXT, LAST };
    static const char *const relations[] = {
        [FIRST] = "first", [PREV] = "prev", [NEXT] = "next", [LAST] = "last"
    };
    unsigned seen = 0;
    do {
        s += strspn(s, " \t");
        if (*s++ != '<') return false;
        size_t target = strcspn(s, "<>\" \t\r\n");
        if (!target || s[target] != '>') return false;
        for (size_t i = 0; i < target; i++)
            if ((unsigned char)s[i] <= 32 || (unsigned char)s[i] >= 127) return false;
        s += target + 1;
        s += strspn(s, " \t");
        if (*s++ != ';') return false;
        s += strspn(s, " \t");
        if (strncmp(s, "rel=\"", 5)) return false;
        s += 5;
        size_t length = strcspn(s, "\"");
        if (s[length] != '"') return false;
        unsigned i = 0;
        while (i < sizeof relations / sizeof relations[0] &&
               (strlen(relations[i]) != length || strncmp(s, relations[i], length))) i++;
        if (i == sizeof relations / sizeof relations[0] || (seen & (1u << i))) return false;
        seen |= 1u << i;
        s += length + 1;
        s += strspn(s, " \t");
        if (!*s) {
            *next = (seen & (1u << NEXT)) != 0;
            return *next || !(seen & (1u << LAST));
        }
    } while (*s++ == ',');
    return false;
}

static size_t headers(char *raw,size_t size,size_t count,void *context)
{
    struct response *r=context;
    size_t n=size*count;
    if(n>8192 || r->headers+n>32768 || memchr(raw,0,n)) goto bad;
    r->headers+=n;
    char line[8193];
    memcpy(line,raw,n);
    while(n && (line[n-1]=='\r' || line[n-1]=='\n' || line[n-1]==' ' || line[n-1]=='\t')) n--;
    line[n]=0;
    if(!strncmp(line,"HTTP/",5)) {
        char *s=strchr(line,' ');
        if(!s || sscanf(s+1,"%3d",&r->code)!=1 || r->code<100) goto bad;
        r->length_seen=r->next=r->link_seen=r->encoding=r->rate=false;
        r->location[0]=0;
    } else if(n) {
        if(line[0]==' ' || line[0]=='\t') goto bad;
        char *s=strchr(line,':');
        if(!s) goto bad;
        *s++=0;
        while(*s==' ' || *s=='\t') s++;
        if(!strcasecmp(line,"Location")) {
            if(r->location[0] || !*s || strlen(s)>=sizeof r->location) goto bad;
            strcpy(r->location,s);
        } else if(!strcasecmp(line,"Content-Length")) {
            if(r->length_seen || !numeric(s,&r->length)) goto bad;
            r->length_seen=true;
        } else if(!strcasecmp(line,"Content-Encoding")) {
            if(strcasecmp(s,"identity")) r->encoding=true;
        } else if(!strcasecmp(line,"Link")) {
            if(r->link_seen) goto bad;
            r->link_seen=true;
            if (r->strict_links) {
                if (!list_links(s, &r->next)) goto bad;
            } else r->next=strstr(s,"rel=\"next\"")!=NULL;
        } else if(!strcasecmp(line,"Retry-After") ||
                  (!strcasecmp(line,"X-RateLimit-Remaining") && !strcmp(s,"0"))) r->rate=true;
    }
    return size*count;
bad:
    r->bad=true;
    return 0;
}

static size_t body(char *data,size_t size,size_t count,void *context)
{
    struct response *r=context;
    size_t n=size*count;
    if(r->code!=200) {
        if(n>OTA_JSON-r->ignored) {r->bad=true; return 0;}
        r->ignored+=n;
        return n;
    }
    if(r->encoding || n>r->cap-r->used ||
       (r->length_seen && (r->length>r->cap || r->used+n>r->length))) {
        r->bad=true;
        return 0;
    }
    if(r->fd>=0) {
        size_t sent=0;
        while(sent<n) {
            ssize_t wrote=write(r->fd,data+sent,n-sent);
            if(wrote<0 && errno==EINTR) continue;
            if(wrote<=0) return 0;
            sent+=(size_t)wrote;
        }
    } else memcpy(r->body+r->used,data,n);
    r->used+=n;
    return n;
}

struct connected {
    int fd, handed;
    struct sockaddr_storage peer;
    socklen_t length;
};

static curl_socket_t socket_for(void *opaque,curlsocktype type,struct curl_sockaddr *addr)
{
    struct connected *connection=opaque;
    if(type!=CURLSOCKTYPE_IPCXN || connection->fd<0 ||
       addr->addrlen!=connection->length || addr->family!=connection->peer.ss_family ||
       (addr->socktype & ~(SOCK_CLOEXEC | SOCK_NONBLOCK))!=SOCK_STREAM ||
       !ota_public(&addr->addr,addr->addrlen))
        return CURL_SOCKET_BAD;
    /* Compare address and port, independently of sockaddr padding. */
    const struct sockaddr *peer=(const struct sockaddr *)&connection->peer;
    if(addr->family==AF_INET) {
        if(((const struct sockaddr_in *)&addr->addr)->sin_addr.s_addr!=
           ((const struct sockaddr_in *)peer)->sin_addr.s_addr) return CURL_SOCKET_BAD;
    } else if(memcmp(&((const struct sockaddr_in6 *)&addr->addr)->sin6_addr,
                     &((const struct sockaddr_in6 *)peer)->sin6_addr,16)) return CURL_SOCKET_BAD;
    connection->handed=connection->fd;
    connection->fd=-1;
    return connection->handed;
}

static int socket_options(void *opaque,curl_socket_t fd,curlsocktype type)
{
    struct connected *connection=opaque;
    return type==CURLSOCKTYPE_IPCXN && fd==connection->handed?
        CURL_SOCKOPT_ALREADY_CONNECTED:CURL_SOCKOPT_ERROR;
}

static bool append(struct curl_slist **list,const char *entry)
{
    struct curl_slist *next=curl_slist_append(*list,entry);
    if(!next) return false;
    *list=next;
    return true;
}

static int request(int channel,const char *url,const char *auth,bool binary,struct response *r,uint64_t deadline)
{
    CURL *curl=curl_easy_init();
    struct curl_slist *list=NULL,*resolve=NULL;
    struct connected connected={.fd=-1,.handed=-1};
    int error=OTA_NETWORK;
    uint64_t now=millis();
    if(!curl || !now || now>=deadline) goto done;
    bool api=!strncmp(url,"https://" OTA_HOST "/",sizeof("https://" OTA_HOST "/")-1);
    if(!api && !ota_redirect(url)) goto done;
    const char *host=api?OTA_HOST:OTA_CDN;
    int timeout=deadline-now<10000?(int)(deadline-now):10000;
    connected.fd=ota_connected_socket(channel,api?OTA_API:OTA_ASSET,timeout,
                                       &connected.peer,&connected.length);
    if(connected.fd<0) {
        if(connected.fd==OTA_SOCKET_TIMEOUT) error=OTA_CONNECTOR_TIMEOUT;
        else if(connected.fd==OTA_SOCKET_CHANNEL) error=OTA_CONNECTOR_CHANNEL;
        else if(connected.fd!=OTA_SOCKET_UNAVAILABLE) error=OTA_ISOLATION;
        goto done;
    }
    now=millis();
    if(!now || now>=deadline) goto done;
    char ip[INET6_ADDRSTRLEN],entry[128];
    bool ipv6=connected.peer.ss_family==AF_INET6;
    const void *address=ipv6?(const void *)&((struct sockaddr_in6 *)&connected.peer)->sin6_addr:
                            (const void *)&((struct sockaddr_in *)&connected.peer)->sin_addr;
    if(!inet_ntop(connected.peer.ss_family,address,ip,sizeof ip)) goto done;
    snprintf(entry,sizeof entry,"%s:443:%s%s%s",host,ipv6?"[":"",ip,ipv6?"]":"");
    if(!append(&resolve,entry)) goto done;
    if (api) {
#if OTA_PUBLIC
        (void)auth;
#else
        if (auth && !append(&list, auth)) goto done;
#endif
        if (!append(&list, "X-GitHub-Api-Version: 2026-03-10") ||
            !append(&list, binary ? "Accept: application/octet-stream" :
                                   "Accept: application/vnd.github+json")) goto done;
    }
#define OPT(name,data) if(curl_easy_setopt(curl,CURLOPT_##name,data)!=CURLE_OK) goto done
    OPT(URL,url);
    OPT(RESOLVE,resolve);
    OPT(PROTOCOLS_STR,"https");
    OPT(FOLLOWLOCATION,0L);
    OPT(HTTP_CONTENT_DECODING,0L);
    OPT(PROXY,"");
    OPT(NETRC,(long)CURL_NETRC_IGNORED);
    OPT(UNRESTRICTED_AUTH,0L);
    OPT(USERAGENT,"Brickby-OTA/1");
    OPT(SSL_VERIFYPEER,1L);
    OPT(SSL_VERIFYHOST,2L);
    OPT(SSLVERSION,(long)CURL_SSLVERSION_TLSv1_2);
    OPT(CAINFO,OTA_CA);
    OPT(NOSIGNAL,1L);
    OPT(TIMEOUT_MS,(long)(deadline-now));
    OPT(CONNECTTIMEOUT_MS,10000L);
    OPT(LOW_SPEED_LIMIT,1L);
    OPT(LOW_SPEED_TIME,20L);
    OPT(OPENSOCKETFUNCTION,socket_for);
    OPT(OPENSOCKETDATA,&connected);
    OPT(SOCKOPTFUNCTION,socket_options);
    OPT(SOCKOPTDATA,&connected);
    OPT(HTTPHEADER,list);
    OPT(HEADERFUNCTION,headers);
    OPT(HEADERDATA,r);
    OPT(WRITEFUNCTION,body);
    OPT(WRITEDATA,r);
#undef OPT
    CURLcode result=curl_easy_perform(curl);
    if(r->bad) error=OTA_METADATA;
    else if(result==CURLE_PEER_FAILED_VERIFICATION || result==CURLE_SSL_CONNECT_ERROR ||
            result==CURLE_SSL_CACERT_BADFILE || result==CURLE_SSL_CERTPROBLEM)
        error=OTA_TLS;
    else if(result==CURLE_WRITE_ERROR && r->fd>=0) error=OTA_STORAGE;
    else if(result==CURLE_OK) {
        if(r->code==200 && !r->encoding && (!r->length_seen || r->used==r->length)) error=OTA_OK;
        else if(r->code==302 && r->location[0]) error=OTA_OK;
        else if(r->code==429 || (r->code==403 && r->rate)) error=OTA_RATE;
        else if(r->code==401 || r->code==403 || r->code==404) error=OTA_AUTH;
        else if(r->code>=500 && r->code<=599) error=OTA_NETWORK;
        else error=OTA_METADATA;
    }
done:
    if(curl) curl_easy_cleanup(curl);
    if(connected.fd>=0) close(connected.fd);
    curl_slist_free_all(resolve);
#if !OTA_PUBLIC
    for(struct curl_slist *entry=list;entry;entry=entry->next)
        if(!strncmp(entry->data,"Authorization:",14)) explicit_bzero(entry->data,strlen(entry->data));
#endif
    curl_slist_free_all(list);
    return error;
}

static int json_reply(int channel, const char *url, const char *auth,
                      struct response *reply, uint64_t deadline, bool strict_links)
{
    *reply = (struct response){.cap = OTA_JSON, .fd = -1, .strict_links = strict_links};
    int error = request(channel, url, auth, false, reply, deadline);
    return !error && reply->code != 200 ? OTA_METADATA : error;
}

static int json(int channel, const char *url, const char *auth,
                struct response *reply, uint64_t deadline)
{
    return json_reply(channel, url, auth, reply, deadline, false);
}

static int enumerate_assets(int channel, const char *auth, uint64_t deadline,
                            uint64_t release, const char *tag, struct response *reply,
                            struct ota_result *asset, bool strict_links)
{
    uint64_t seen[ASSET_REQUEST_LIMIT * ASSET_PAGE_SIZE];
    size_t count = 0;
    bool advertised_next = false;
    for (unsigned page = 1; page <= ASSET_REQUEST_LIMIT; page++) {
        char url[sizeof api + 80];
        snprintf(url, sizeof url, "%s/releases/%" PRIu64 "/assets?per_page=%u&page=%u",
                 api, release, (unsigned)ASSET_PAGE_SIZE, page);
        int error = json_reply(channel, url, auth, reply, deadline, strict_links);
        if (error) return error;
        size_t before = count;
        if (!ota_assets(reply->body, reply->used, tag, asset, seen, &count))
            return OTA_METADATA;
        size_t entries = count - before;
        if (entries > ASSET_PAGE_SIZE ||
            (strict_links && !entries && (advertised_next || reply->next)))
            return OTA_METADATA;
        advertised_next = reply->next;
        if (!advertised_next && entries < ASSET_PAGE_SIZE) return OTA_OK;
    }
    return OTA_METADATA;
}

static int discover_pages(int channel, const char *auth, uint64_t deadline,
                          uint64_t floor, struct response *reply,
                          struct ota_discovered_release *result)
{
    int error = json(channel, api, auth, reply, deadline);
    if (error) return error;
    if (!ota_repository(reply->body, reply->used)) return OTA_METADATA;

    struct ota_release_scan scan = {.floor = floor};
    bool advertised_next = false;
    for (unsigned page = 1; page <= RELEASE_REQUEST_LIMIT; page++) {
        char url[sizeof api + 64];
        snprintf(url, sizeof url, "%s/releases?per_page=%u&page=%u", api,
                 (unsigned)OTA_RELEASE_PAGE_LIMIT, page);
        error = json_reply(channel, url, auth, reply, deadline, true);
        if (error) return error;
        size_t entries;
        if (!ota_release_page(reply->body, reply->used, &scan, &entries) ||
            (!entries && (advertised_next || reply->next))) return OTA_METADATA;

        /* A full page without a next hint still needs a terminal page. */
        advertised_next = reply->next;
        if (!advertised_next && entries < OTA_RELEASE_PAGE_LIMIT) {
            uint64_t now = millis();
            if (!now || now >= deadline) return OTA_NETWORK;
            if (!scan.best_id) return OTA_NO_UPDATE;
            result->id = scan.best_id;
            memcpy(result->tag, scan.best_tag, sizeof result->tag);
            return OTA_OK;
        }
    }
    return OTA_METADATA;
}

static int discover_metadata(int channel, const char *auth, uint64_t deadline,
                             uint64_t floor, struct ota_discovered_release *result)
{
    struct response reply;
    struct ota_discovered_release selected = {0};
    int error = discover_pages(channel, auth, deadline, floor, &reply, &selected);
    if (error) return error;

    char url[sizeof api + sizeof selected.tag + sizeof "/releases/tags/"];
    snprintf(url, sizeof url, "%s/releases/tags/%s", api, selected.tag);
    error = json(channel, url, auth, &reply, deadline);
    if (error) return error;
    uint64_t verified_id;
    if (!ota_release(reply.body, reply.used, selected.tag, &verified_id) ||
        verified_id != selected.id) return OTA_METADATA;

    error = enumerate_assets(channel, auth, deadline, verified_id, selected.tag,
                             &reply, &selected.asset, true);
    if (error) return error;
    uint64_t now = millis();
    if (!now || now >= deadline) return OTA_NETWORK;
    if (!selected.asset.id) return OTA_ASSET_MISSING;

    *result = selected;
    return OTA_OK;
}

int ota_discover_release(uint64_t floor, int channel, struct ota_discovered_release *result)
{
    if (!result) return OTA_METADATA;
    *result = (struct ota_discovered_release){0};
    struct authorization auth = {0};
    int error = OTA_AUTH;
    if (prepare_authorization(&auth)) {
        error = OTA_TLS;
        if (curl_global_init(CURL_GLOBAL_DEFAULT) == 0) {
            uint64_t start = millis();
            error = start ? discover_metadata(channel, auth.header, start + META_TIMEOUT_MS, floor, result)
                          : OTA_NETWORK;
            curl_global_cleanup();
        }
    }
    explicit_bzero(&auth, sizeof auth);
    return error;
}

int ota_exchange(const char *tag,int fd,bool inspect,int events,int channel,struct ota_result *result)
{
    struct authorization auth = {0};
    char url[4097];
    int error=OTA_AUTH;
    bool initialized=false;
    if(!prepare_authorization(&auth)) goto done;
    error=OTA_TLS;
    if(curl_global_init(CURL_GLOBAL_DEFAULT)!=0) goto done;
    initialized=true;
    struct response reply;
    uint64_t start=millis(), deadline=start+META_TIMEOUT_MS, release;
    error=json(channel,api,auth.header,&reply,deadline);
    if(error) goto done;
    if(!ota_repository(reply.body,reply.used)) {error=OTA_METADATA; goto done;}
    snprintf(url,sizeof url,"%s/releases/tags/%s",api,tag);
    error=json(channel,url,auth.header,&reply,deadline);
    if(error) goto done;
    if(!ota_release(reply.body,reply.used,tag,&release)) {error=OTA_METADATA; goto done;}
    error=enumerate_assets(channel,auth.header,deadline,release,tag,&reply,result,false);
    if(error) goto done;
    if(!result->id) {error=OTA_NO_UPDATE; goto done;}
    if(inspect) {error=OTA_OK; goto done;}
    struct ota_result metadata=*result;
    metadata.error=OTA_OK;
    if(events>=0 && write(events,&metadata,sizeof metadata)!=sizeof metadata) {
        error=OTA_STORAGE;
        goto done;
    }
    for(unsigned attempt=0;attempt<2;attempt++) {
        if(ftruncate(fd,0)<0 || lseek(fd,0,SEEK_SET)!=0) {error=OTA_STORAGE; goto done;}
        snprintf(url,sizeof url,"%s/releases/assets/%" PRIu64,api,result->id);
        for(unsigned hop=0;hop<=2;hop++) {
            reply=(struct response){.cap=result->size,.fd=fd};
            error=request(channel,url,hop?NULL:auth.header,true,&reply,start+300000);
            if(error) break;
            if(reply.code==200) {
                error=reply.used==result->size ? OTA_OK : OTA_METADATA;
                goto done;
            }
            if(hop==2 || !ota_redirect(reply.location)) {error=OTA_METADATA; goto done;}
            strcpy(url,reply.location);
        }
        if(error!=OTA_NETWORK) break;
    }
done:
    if(initialized) curl_global_cleanup();
    explicit_bzero(&auth,sizeof auth);
    explicit_bzero(url,sizeof url);
    return error;
}
