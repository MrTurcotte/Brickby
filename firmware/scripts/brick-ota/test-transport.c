/* SPDX-License-Identifier: GPL-3.0-or-later */
#define _GNU_SOURCE
#include "ota.h"
#include <assert.h>
#include <arpa/inet.h>
#include <curl/curl.h>
#include <fcntl.h>
#include <stdarg.h>
#include <stdlib.h>
#include <unistd.h>
#include <time.h>
#include "test-repository.h"

static CURLcode fake_setopt(CURL *,CURLoption,...);
static CURLcode fake_perform(CURL *);
static int fake_connected(int,enum ota_host,int,struct sockaddr_storage *,socklen_t *);
static int fixture_clock(clockid_t, struct timespec *);
static ssize_t fixture_read(int, void *, size_t);
#undef curl_easy_setopt
#define curl_easy_setopt fake_setopt
#define curl_easy_perform fake_perform
#define ota_connected_socket fake_connected
#define clock_gettime fixture_clock
#define read fixture_read
#include "transport.c"
#undef read
#undef clock_gettime

static uint64_t requests, connections;
static const char *scenario;
static struct response *reply;
static const char *url;
static struct curl_slist *sent_headers;
static bool peer, host, no_follow, no_proxy, ca, socket_policy;
static struct connected *socket_data;
static curl_sockopt_callback sockopt;
static struct curl_slist *resolved;
static enum ota_host requested_host;
static bool measuring_input;
static size_t credential_reads;

static int fake_connected(int channel,enum ota_host selection,int timeout,
                          struct sockaddr_storage *storage,socklen_t *length)
{
    assert(channel==42 && timeout>0 && timeout<=10000);
    if (measuring_input && !OTA_PUBLIC) assert(fcntl(STDIN_FILENO,F_GETFD)<0 && errno==EBADF);
    connections++;
    requested_host=selection;
    struct sockaddr_in addr={.sin_family=AF_INET,.sin_port=htons(443)};
    assert(inet_pton(AF_INET,selection==OTA_API?"140.82.116.3":"185.199.108.133",&addr.sin_addr)==1);
    memcpy(storage,&addr,sizeof addr);
    *length=sizeof addr;
    return open("/dev/null",O_RDONLY|O_CLOEXEC);
}

static CURLcode fake_setopt(CURL *handle,CURLoption option,...)
{
    (void)handle;
    va_list args;
    va_start(args,option);
    switch(option) {
    case CURLOPT_URL: url=va_arg(args,const char *);break;
    case CURLOPT_SSL_VERIFYPEER: peer=va_arg(args,long)==1;break;
    case CURLOPT_SSL_VERIFYHOST: host=va_arg(args,long)==2;break;
    case CURLOPT_FOLLOWLOCATION: no_follow=va_arg(args,long)==0;break;
    case CURLOPT_PROXY: no_proxy=!strcmp(va_arg(args,const char *),"");break;
    case CURLOPT_CAINFO: ca=!strcmp(va_arg(args,const char *),OTA_CA);break;
    case CURLOPT_OPENSOCKETFUNCTION: socket_policy=va_arg(args,curl_opensocket_callback)==socket_for;break;
    case CURLOPT_OPENSOCKETDATA: socket_data=va_arg(args,struct connected *);break;
    case CURLOPT_SOCKOPTFUNCTION: sockopt=va_arg(args,curl_sockopt_callback);break;
    case CURLOPT_RESOLVE: resolved=va_arg(args,struct curl_slist *);break;
    case CURLOPT_HTTPHEADER: sent_headers=va_arg(args,struct curl_slist *);break;
    case CURLOPT_HEADERDATA: reply=va_arg(args,struct response *);break;
    default: break;
    }
    va_end(args);
    return CURLE_OK;
}

static void line(const char *s)
{
    assert(headers((char *)s,1,strlen(s),reply)==strlen(s));
}

static CURLcode data(const char *s)
{
    size_t n=strlen(s);
    return body((char *)s,1,n,reply)==n?CURLE_OK:CURLE_WRITE_ERROR;
}

#define LIST_RELEASE(ID,TAG,DRAFT,PRE) \
    "{\"id\":" #ID ",\"tag_name\":\"" TAG "\",\"draft\":" #DRAFT \
    ",\"prerelease\":" #PRE ",\"published_at\":\"2026-12-07T00:00:00Z\"}"

#define LINK_NEXT "Link: <https://ignored.test/?page=999>; rel=\"next\"\r\n"
#define LINK_END "Link: <https://ignored.test/?page=1>; rel=\"prev\", <https://ignored.test/>; rel=\"first\"\r\n"

static const struct list_page {
    const char *body, *link, *second_link;
    unsigned generated;
} *list_pages;

static const struct discovery_metadata_fixture {
    uint64_t id;
    const char *tag, *tag_reply;
    const struct list_page *assets;
    size_t asset_pages;
} *metadata_fixture;
#define FIXTURE_DIGEST "aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa"
#define ASSET(ID,TAG,SIZE,STATE,DIGEST) \
    "{\"id\":" #ID ",\"name\":\"brick-ab-v1-" TAG ".bbup\",\"size\":" #SIZE \
    ",\"state\":\"" STATE "\",\"digest\":\"" DIGEST "\"}"
#define VALID_ASSET(ID,TAG) ASSET(ID,TAG,3,"uploaded","sha256:" FIXTURE_DIGEST)

static ssize_t fixture_read(int fd, void *buffer, size_t size)
{
    if (measuring_input) {
        assert(fd == STDIN_FILENO && size == 1);
        credential_reads++;
    }
    return read(fd, buffer, size);
}
static size_t list_count;
static uint64_t fake_ms, expire_at_request;
static bool unpinned_repository, other_visibility;
static const char wrong_repository[] =
    "{\"id\":1,\"full_name\":\"MrTurcotte/brickby-releases\","
    "\"private\":" FIXTURE_PRIVATE ",\"visibility\":\"" FIXTURE_VISIBILITY "\"}";
static const char wrong_visibility[] =
    "{\"id\":1485037244,\"full_name\":\"MrTurcotte/brickby-releases\","
    "\"private\":" OTHER_PRIVATE ",\"visibility\":\"" OTHER_VISIBILITY "\"}";

static int fixture_clock(clockid_t id, struct timespec *t)
{
    if (!fake_ms) return clock_gettime(id,t);
    assert(id == CLOCK_MONOTONIC);
    *t = (struct timespec){.tv_sec = (time_t)(fake_ms / 1000),
                           .tv_nsec = (long)(fake_ms % 1000) * 1000000};
    return 0;
}

static bool page_headers(const struct list_page *fixture_page)
{
    line("HTTP/2 200\r\n");
    const char *links[] = {fixture_page->link, fixture_page->second_link};
    for (unsigned i = 0; i < 2 && links[i]; i++) {
        size_t n = strlen(links[i]);
        if (headers((char *)links[i], 1, n, reply) != n) return false;
    }
    return true;
}

static CURLcode release_list_response(void)
{
    unsigned page = (unsigned)requests - 1;
    char expected[128];
    snprintf(expected, sizeof expected, "https://" OTA_HOST OTA_PREFIX
             "/releases?per_page=20&page=%u", page);
    assert(page <= list_count && !strcmp(url, expected));
    const struct list_page *fixture_page = &list_pages[page - 1];
    if (!page_headers(fixture_page)) return CURLE_WRITE_ERROR;
    if (fixture_page->body) return data(fixture_page->body);
    char json_text[4096] = "[";
    size_t length = 1;
    for (unsigned i = 0; i < fixture_page->generated; i++) {
        unsigned id = page * 100 + i;
        int n = snprintf(json_text + length, sizeof json_text - length,
                         "%s{\"id\":%u,\"tag_name\":\"r%010u-test\","
                         "\"draft\":false,\"prerelease\":false,\"published_at\":\"x\"}",
                         i ? "," : "", id, id);
        assert(n > 0 && (size_t)n < sizeof json_text - length - 1);
        length += (size_t)n;
    }
    strcpy(json_text + length, "]");
    return data(json_text);
}

static CURLcode discovery_metadata_response(void)
{
    const struct discovery_metadata_fixture *meta = metadata_fixture;
    assert(meta);
    char expected[160], json_text[4096];
    if (requests == list_count + 2) {
        snprintf(expected, sizeof expected, "https://" OTA_HOST OTA_PREFIX "/releases/tags/%s", meta->tag);
        assert(!strcmp(url, expected));
        line("HTTP/2 200\r\n");
        if (meta->tag_reply) return data(meta->tag_reply);
        snprintf(json_text, sizeof json_text,
                 "{\"id\":%" PRIu64 ",\"tag_name\":\"%s\",\"draft\":false,"
                 "\"prerelease\":false,\"published_at\":\"x\"}", meta->id, meta->tag);
        return data(json_text);
    }

    unsigned page = (unsigned)(requests - list_count - 2);
    snprintf(expected, sizeof expected, "https://" OTA_HOST OTA_PREFIX
             "/releases/%" PRIu64 "/assets?per_page=20&page=%u", meta->id, page);
    assert(page <= meta->asset_pages && !strcmp(url, expected));
    if (!meta->assets) {
        line("HTTP/2 200\r\n");
        snprintf(json_text, sizeof json_text, "[{\"id\":900,\"name\":\"brick-ab-v1-%s.bbup\","
                 "\"state\":\"uploaded\",\"size\":3,\"digest\":\"sha256:" FIXTURE_DIGEST "\"}]",
                 meta->tag);
        return data(json_text);
    }
    const struct list_page *fixture_page = &meta->assets[page - 1];
    if (!page_headers(fixture_page)) return CURLE_WRITE_ERROR;
    if (fixture_page->body) return data(fixture_page->body);

    size_t length = 1;
    json_text[0] = '[';
    for (unsigned i = 0; i < fixture_page->generated; i++) {
        int n = snprintf(json_text + length, sizeof json_text - length,
                         "%s{\"id\":%u,\"name\":\"other-%u\"}", i ? "," : "", page * 100 + i, i);
        assert(n > 0 && (size_t)n < sizeof json_text - length - 1);
        length += (size_t)n;
    }
    strcpy(json_text + length, "]");
    return data(json_text);
}

static CURLcode fake_perform(CURL *handle)
{
    (void)handle;
    requests++;
    assert(peer && host && no_follow && no_proxy && ca && socket_policy);
    bool asset_host=!strncmp(url,"https://" OTA_CDN "/",sizeof("https://" OTA_CDN "/")-1);
    assert(requested_host==(asset_host?OTA_ASSET:OTA_API));
    assert(resolved && !resolved->next &&
           !strcmp(resolved->data,asset_host?OTA_CDN ":443:185.199.108.133":OTA_HOST ":443:140.82.116.3"));
    struct curl_sockaddr address={.family=AF_INET,.socktype=SOCK_STREAM,
                                  .protocol=IPPROTO_TCP,.addrlen=sizeof(struct sockaddr_in)};
    struct sockaddr_in candidate=*(struct sockaddr_in *)&socket_data->peer;
    candidate.sin_port=htons(80);
    memcpy(&address.addr,&candidate,sizeof candidate);
    assert(socket_for(socket_data,CURLSOCKTYPE_IPCXN,&address)==CURL_SOCKET_BAD);
    candidate.sin_port=htons(443);
    candidate.sin_addr.s_addr=htonl(0x08080808);
    memcpy(&address.addr,&candidate,sizeof candidate);
    assert(socket_for(socket_data,CURLSOCKTYPE_IPCXN,&address)==CURL_SOCKET_BAD);
    memcpy(&address.addr,&socket_data->peer,sizeof candidate);
    int connected=socket_for(socket_data,CURLSOCKTYPE_IPCXN,&address);
    assert(connected>=0 && sockopt(socket_data,connected,CURLSOCKTYPE_IPCXN)==CURL_SOCKOPT_ALREADY_CONNECTED);
    assert(socket_for(socket_data,CURLSOCKTYPE_IPCXN,&address)==CURL_SOCKET_BAD);
    close(connected);
    if(asset_host) assert(!sent_headers);
    else {
        const struct curl_slist *header = sent_headers;
        if (!OTA_PUBLIC) {
            assert(header && !strcmp(header->data,"Authorization: Bearer github_pat_synthetic"));
            header = header->next;
        }
        assert(header && !strcmp(header->data,"X-GitHub-Api-Version: 2026-03-10"));
        header = header->next;
        assert(header && !strcmp(header->data,reply->fd >= 0 ? "Accept: application/octet-stream" :
                                                              "Accept: application/vnd.github+json"));
        assert(!header->next);
    }
    if (list_pages) {
        assert(!asset_host && reply->fd == -1);
        if (requests == expire_at_request) fake_ms += META_TIMEOUT_MS;
        if (requests == 1) {
            assert(!strcmp(url, "https://" OTA_HOST OTA_PREFIX));
            line("HTTP/2 200\r\n");
            return data(unpinned_repository ? wrong_repository : other_visibility ? wrong_visibility : repository_fixture);
        }
        return requests <= list_count + 1 ? release_list_response() : discovery_metadata_response();
    }
    if(!strcmp(scenario,"tls")) return CURLE_PEER_FAILED_VERIFICATION;
    if(!strcmp(scenario,"rate")) {line("HTTP/2 429\r\n");return CURLE_OK;}
    if(!strcmp(scenario,"http-auth")) {line("HTTP/2 404\r\n");return CURLE_OK;}
    if(requests==1) {
        line("HTTP/2 200\r\n");
        if (!strcmp(scenario,"wrong-id")) return data(wrong_repository);
        if (!strcmp(scenario,"wrong-visibility")) return data(wrong_visibility);
        return data(repository_fixture);
    }
    if(requests==2) {
        line("HTTP/2 200\r\n");
        if(!strcmp(scenario,"pre")) return data("{\"id\":1,\"tag_name\":\"r0000000004-test\",\"draft\":false,\"prerelease\":true,\"published_at\":\"x\"}");
        return data("{\"id\":1,\"tag_name\":\"r0000000004-test\",\"draft\":false,\"prerelease\":false,\"published_at\":\"x\"}");
    }
    if(requests>=3 && strstr(url,"/releases/1/assets?")) {
        char page[32];
        snprintf(page,sizeof page,"&page=%" PRIu64,requests-2);
        assert(strstr(url,page));
        if(!strcmp(scenario,"pages") || !strcmp(scenario,"exhausted")) {
            if(requests==3 || !strcmp(scenario,"exhausted")) {
                line("HTTP/2 200\r\n");
                line("Link: <https://ignored.test/>; rel=\"next\"\r\n");
                return data("[]");
            }
        }
        line("HTTP/2 200\r\n");
        if(!strcmp(scenario,"missing")) return data("[]");
        if(!strcmp(scenario,"duplicate")) return data("[{\"id\":3,\"id\":4}]");
        return data("[{\"id\":3,\"size\":3,\"name\":\"brick-ab-v1-r0000000004-test.bbup\","
                    "\"state\":\"uploaded\",\"digest\":\"sha256:aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa\"}]");
    }
    if(requests==4 && (!strcmp(scenario,"redirect") || !strcmp(scenario,"hostile"))) {
        line("HTTP/2 302\r\n");
        line(!strcmp(scenario,"redirect")?"Location: https://" OTA_CDN "/file?secret\r\n":
            "Location: https://release-assets.githubusercontent.com.evil.test/file\r\n");
        return CURLE_OK;
    }
    if(!strcmp(scenario,"timeout")) return CURLE_OPERATION_TIMEDOUT;
    if(!strcmp(scenario,"length")) {
        line("HTTP/2 200\r\n");
        line("Content-Length: 4\r\n");
        return data("ABCD");
    }
    line("HTTP/2 200\r\n");
    if(!strcmp(scenario,"truncated")) return data("AB");
    if(!strcmp(scenario,"overflow")) return data("ABCD");
    return data("ABC");
}

static void fixture(const char *mode,int expected,bool inspect)
{
    requests=connections=credential_reads=0;
    scenario=mode;
    int pipefd[2], saved=dup(0);
    assert(pipe(pipefd)==0 && saved>=0);
    const char *token=!strcmp(mode,"token")?"wrong\n":"github_pat_synthetic\n";
    assert(write(pipefd[1],token,strlen(token))==(ssize_t)strlen(token));
    close(pipefd[1]);
    assert(dup2(pipefd[0],0)==0);
    close(pipefd[0]);
    char file[]="/tmp/ota-fixture.XXXXXX";
    int fd=mkstemp(file);
    assert(fd>=0 && unlink(file)==0);
    struct ota_result response={.error=OTA_ISOLATION};
    int events[2];
    assert(pipe2(events,O_NONBLOCK)==0);
    measuring_input = true;
    assert(ota_exchange("r0000000004-test",fd,inspect,events[1],42,&response)==expected);
    measuring_input = false;
    if (OTA_PUBLIC) {
        assert(credential_reads == 0);
        char unread[32];
        assert(fixture_read(STDIN_FILENO, unread, sizeof unread) == (ssize_t)strlen(token));
        assert(!memcmp(unread,token,strlen(token)));
    } else assert(credential_reads == strlen(token));
    if (!strcmp(mode,"token")) assert(requests == (OTA_PUBLIC ? 3u : 0u));
    if (!strcmp(mode,"http-auth") || !strcmp(mode,"wrong-id") ||
        !strcmp(mode,"wrong-visibility")) assert(connections == 1 && requests == 1);
    if(!inspect && (expected==OTA_OK || requests>3)) {
        struct ota_result metadata;
        assert(read(events[0],&metadata,sizeof metadata)==sizeof metadata &&
               metadata.error==OTA_OK && metadata.id==3 && metadata.size==3);
    }
    close(events[0]);
    close(events[1]);
    if(expected==OTA_OK && !inspect) {
        char s[4]={0};
        assert(pread(fd,s,3,0)==3 && !strcmp(s,"ABC"));
    }
    if(expected!=OTA_OK) assert(lseek(fd,0,SEEK_END)<=3);
    if(!strcmp(mode,"timeout") || !strcmp(mode,"pages")) assert(requests==5);
    if(!strcmp(mode,"exhausted")) assert(requests==6);
    assert(dup2(saved,0)==0);
    close(saved);
    close(fd);
}

static void repository_limits(void)
{
    char json[OTA_JSON+1];
    const size_t prefix=sizeof repository_fixture-3; /* Strip closing brace and LF. */
    assert(ota_repository(repository_fixture,strlen(repository_fixture)));
    memcpy(json,repository_fixture,prefix);
    strcpy(json+prefix,",\"id\":1485037244}");
    assert(!ota_repository(json,strlen(json)));
    strcpy(json+prefix,",\"extra\":{\"key\":0,\"key\":1}}");
    assert(!ota_repository(json,strlen(json)));
    strcpy(json+prefix,",\"extra\":[1,]}");
    assert(!ota_repository(json,strlen(json)));

    size_t used=prefix;
    for(unsigned n=94;n<128;n++) {
        int added=snprintf(json+used,sizeof json-used,",\"fixture_%u\":null",n);
        assert(added>0 && (size_t)added<sizeof json-used);
        used+=(size_t)added;
    }
    strcpy(json+used,"}");
    assert(ota_repository(json,used+1));
    strcpy(json+used,",\"overflow\":false}");
    assert(!ota_repository(json,strlen(json)));

    memcpy(json,repository_fixture,sizeof repository_fixture-1);
    memset(json+sizeof repository_fixture-1,' ',sizeof json-sizeof repository_fixture+1);
    assert(ota_repository(json,OTA_JSON));
    assert(!ota_repository(json,OTA_JSON+1));
    const char inconsistent[] =
        "{\"id\":1485037244,\"full_name\":\"MrTurcotte/brickby-releases\","
        "\"private\":" FIXTURE_PRIVATE ",\"visibility\":\"" OTHER_VISIBILITY "\"}";
    const char internal[] =
        "{\"id\":1485037244,\"full_name\":\"MrTurcotte/brickby-releases\","
        "\"private\":" FIXTURE_PRIVATE ",\"visibility\":\"internal\"}";
    assert(!ota_repository(inconsistent,sizeof inconsistent-1));
    assert(!ota_repository(internal,sizeof internal-1));
    const char wrong_type[]="{\"id\":\"1485037244\","
        "\"full_name\":\"MrTurcotte/brickby-releases\",\"private\":true}";
    assert(!ota_repository(wrong_type,sizeof wrong_type-1));
    puts("PASS: 94-member GitHub response, duplicate keys, 128/129 members, malformed JSON and byte limit");
}

static void socket_types(void)
{
    const int flags[]={0,SOCK_CLOEXEC,SOCK_NONBLOCK,SOCK_CLOEXEC|SOCK_NONBLOCK};
    struct sockaddr_in peer={.sin_family=AF_INET,.sin_port=htons(443)};
    assert(inet_pton(AF_INET,"140.82.116.3",&peer.sin_addr)==1);
    struct curl_sockaddr address={.family=AF_INET,.addrlen=sizeof peer,.protocol=IPPROTO_TCP};
    memcpy(&address.addr,&peer,sizeof peer);
    for(size_t i=0;i<sizeof flags/sizeof flags[0];i++) {
        struct connected connection={.fd=42,.handed=-1,.length=sizeof peer};
        memcpy(&connection.peer,&peer,sizeof peer);
        address.socktype=SOCK_DGRAM|flags[i];
        assert(socket_for(&connection,CURLSOCKTYPE_IPCXN,&address)==CURL_SOCKET_BAD);
        address.socktype=SOCK_STREAM|flags[i]|0x40000000;
        assert(socket_for(&connection,CURLSOCKTYPE_IPCXN,&address)==CURL_SOCKET_BAD);
        assert(connection.fd==42 && connection.handed==-1);
        address.socktype=SOCK_STREAM|flags[i];
        assert(socket_for(&connection,CURLSOCKTYPE_IPCXN,&address)==42);
        assert(socket_options(&connection,42,CURLSOCKTYPE_IPCXN)==CURL_SOCKOPT_ALREADY_CONNECTED);
        assert(socket_for(&connection,CURLSOCKTYPE_IPCXN,&address)==CURL_SOCKET_BAD);
    }
    puts("PASS: curl stream socket type accepts known flags and rejects invalid types and unknown flags");
}

static void discover_case(const char *name, const struct list_page *pages, size_t count,
                          uint64_t floor, int expected, const struct discovery_metadata_fixture *meta,
                          size_t expected_calls, uint64_t asset_id)
{
    list_pages = pages;
    list_count = count;
    metadata_fixture = meta;
    requests = connections = credential_reads = 0;
    fake_ms = 1000;
    int saved = dup(STDIN_FILENO), pipefd[2];
    assert(saved >= 0 && pipe(pipefd) == 0);
    static const char token[] = "github_pat_synthetic\n";
    assert(write(pipefd[1], token, sizeof token - 1) == sizeof token - 1);
    close(pipefd[1]);
    assert(dup2(pipefd[0], STDIN_FILENO) == STDIN_FILENO);
    close(pipefd[0]);
    struct ota_discovered_release discovered;
    memset(&discovered, 0xff, sizeof discovered);
    measuring_input = true;
    assert(ota_discover_release(floor, 42, &discovered) == expected);
    measuring_input = false;
    assert(credential_reads == (OTA_PUBLIC ? 0 : sizeof token - 1));
    if (OTA_PUBLIC) {
        char unread[sizeof token];
        assert(fixture_read(STDIN_FILENO,unread,sizeof unread) == sizeof token - 1);
        assert(!memcmp(unread,token,sizeof token - 1));
    }
    assert(requests == expected_calls && connections == requests && connections <= 11);
    if (expected == OTA_OK) {
        assert(meta && discovered.id == meta->id && !strcmp(discovered.tag, meta->tag));
        assert(discovered.asset.id == asset_id && discovered.asset.size == 3 &&
               !strcmp(discovered.asset.digest, FIXTURE_DIGEST) && discovered.asset.error == OTA_OK);
    } else {
        const char empty_tag[sizeof discovered.tag] = {0};
        const char empty_digest[sizeof discovered.asset.digest] = {0};
        assert(!discovered.id && !discovered.asset.id && !discovered.asset.size &&
               !discovered.asset.error && !memcmp(discovered.tag, empty_tag, sizeof empty_tag) &&
               !memcmp(discovered.asset.digest, empty_digest, sizeof empty_digest));
    }
    assert(dup2(saved, STDIN_FILENO) == STDIN_FILENO);
    close(saved);
    list_pages = NULL;
    metadata_fixture = NULL;
    fake_ms = expire_at_request = 0;
    unpinned_repository = other_visibility = false;
    printf("PASS discovery: %s (%" PRIu64 " HTTP calls)\n", name, requests);
}

static void discover_fixture(const char *name, const struct list_page *pages, size_t count,
                             uint64_t floor, int expected, uint64_t id, const char *tag)
{
    const struct discovery_metadata_fixture selected = {.id=id, .tag=tag, .asset_pages=1};
    discover_case(name, pages, count, floor, expected, id ? &selected : NULL,
                  count + 1 + (id ? 2 : 0), 900);
}

static void discovery(void)
{
    static const struct list_page normal[] = {
        {.body="[" LIST_RELEASE(9,"r0000000009-old",false,false) ","
                    LIST_RELEASE(11,"r0000000011-stable",false,false) ","
                    LIST_RELEASE(15,"r0000000099-draft",true,false) "]",
         .link=LINK_NEXT},
        {.body="[" LIST_RELEASE(13,"r0000000013-stable",false,false) ","
                    LIST_RELEASE(14,"r0000000012-stable",false,false) ","
                    LIST_RELEASE(16,"r0000000098-preview",false,true) "]",
         .link=LINK_END}
    };
    discover_fixture("unsorted pages, inert Link targets, draft and prerelease exclusion",
                      normal, 2, 9, OTA_OK, 13, "r0000000013-stable");
    discover_fixture("completed scan with every release at or below floor",
                      normal, 2, 13, OTA_NO_UPDATE, 0, "");
    static const struct list_page empty[] = {{.body="[]"}};
    discover_fixture("empty repository release list", empty, 1, 0, OTA_NO_UPDATE, 0, "");
    static const struct list_page duplicate[] = {
        {.body="[" LIST_RELEASE(9,"r0000000009-old",false,false) "]", .link=LINK_NEXT},
        {.body="[" LIST_RELEASE(9,"r0000000010-stable",false,false) "]"}
    };
    discover_fixture("duplicate ID across pages", duplicate, 2, 0, OTA_METADATA, 0, "");
    static const struct list_page ambiguous[] = {
        {.body="[" LIST_RELEASE(9,"r0000000009-old",false,false) "]", .link=LINK_NEXT},
        {.body="[" LIST_RELEASE(10,"r0000000009-conflict",false,false) "]"}
    };
    discover_fixture("ambiguous canonical sequence across pages below floor",
                      ambiguous, 2, 10, OTA_METADATA, 0, "");
    static const struct list_page bad_link[] = {
        {.body="[]", .link="Link: <https://ignored.test/>; rel=\"next\r\n"}
    };
    discover_fixture("malformed Link", bad_link, 1, 0, OTA_METADATA, 0, "");
    static const struct list_page double_link[] = {
        {.body="[]", .link=LINK_NEXT, .second_link=LINK_END}
    };
    discover_fixture("repeated Link header", double_link, 1, 0, OTA_METADATA, 0, "");
    static const struct list_page missing_next[] = {
        {.body="[]", .link="Link: <https://ignored.test/>; rel=\"last\"\r\n"}
    };
    discover_fixture("last relation without next", missing_next, 1, 0, OTA_METADATA, 0, "");
    static const struct list_page empty_next[] = {
        {.body="[" LIST_RELEASE(9,"r0000000009-old",false,false) "]", .link=LINK_NEXT},
        {.body="[]"}
    };
    discover_fixture("advertised next page is empty", empty_next, 2, 0, OTA_METADATA, 0, "");
    static const struct list_page full[] = {
        {.generated=20}, {.generated=20}, {.generated=20}, {.generated=20}, {.body="[]"}
    };
    discover_fixture("80 releases with empty terminal page", full, 5, 0, OTA_OK, 419,
                      "r0000000419-test");
    static const struct list_page exhausted[] = {
        {.generated=20}, {.generated=20}, {.generated=20}, {.generated=20}, {.generated=1}
    };
    discover_fixture("pagination exceeds 80 releases", exhausted, 5, 0, OTA_METADATA, 0, "");
    static const struct list_page continued[] = {
        {.generated=1,.link=LINK_NEXT}, {.generated=1,.link=LINK_NEXT},
        {.generated=1,.link=LINK_NEXT}, {.generated=1,.link=LINK_NEXT},
        {.generated=1,.link=LINK_NEXT}
    };
    discover_fixture("fifth page still advertises continuation", continued, 5, 0,
                      OTA_METADATA, 0, "");
    static const struct list_page oversized[] = {{.generated=21}};
    discover_fixture("page exceeds 20 releases", oversized, 1, 0, OTA_METADATA, 0, "");
    static const struct list_page malformed[] = {{.body="[{}]"}};
    discover_fixture("invalid release metadata", malformed, 1, 0, OTA_METADATA, 0, "");
    char large_body[OTA_JSON + 2];
    memset(large_body, ' ', sizeof large_body - 1);
    large_body[sizeof large_body - 1] = 0;
    const struct list_page large[] = {{.body=large_body}};
    discover_fixture("page exceeds response byte limit", large, 1, 0, OTA_METADATA, 0, "");
    unpinned_repository = true;
    discover_fixture("repository identity mismatch", empty, 0, 0, OTA_METADATA, 0, "");
    other_visibility = true;
    discover_fixture("opposite repository visibility", empty, 0, 0, OTA_METADATA, 0, "");
    expire_at_request = 2;
    discover_fixture("shared deadline expired before next connector request",
                      normal, 1, 0, OTA_NETWORK, 0, "");
    expire_at_request = 3;
    discover_fixture("shared deadline expired before publishing selection",
                      normal, 2, 0, OTA_NETWORK, 0, "");
}

static void metadata_discovery(void)
{
#define HIGHEST "r0000000013-stable"
#define OLDER "r0000000011-stable"
    static const struct list_page releases[] = {
        {.body="[" LIST_RELEASE(13,HIGHEST,false,false) ","
                    LIST_RELEASE(11,OLDER,false,false) "]"}
    };
    struct discovery_metadata_fixture meta = {.id=13, .tag=HIGHEST};
    static const struct {
        const char *name, *tag_response;
    } revalidation[] = {
        {"tag substitution", LIST_RELEASE(13,OLDER,false,false)},
        {"release ID substitution", LIST_RELEASE(14,HIGHEST,false,false)},
        {"selected release became a draft", LIST_RELEASE(13,HIGHEST,true,false)},
        {"selected release became a prerelease", LIST_RELEASE(13,HIGHEST,false,true)},
    };
    for (size_t i = 0; i < sizeof revalidation / sizeof revalidation[0]; i++) {
        meta.tag_reply = revalidation[i].tag_response;
        discover_case(revalidation[i].name, releases, 1, 0, OTA_METADATA, &meta, 3, 0);
    }
    meta.tag_reply = NULL;

    static const struct {
        const char *name, *body;
        int error;
    } asset_validation[] = {
        {"missing highest-release asset with older canonical asset present",
         "[" VALID_ASSET(901,OLDER) "]", OTA_ASSET_MISSING},
        {"empty selected asset list", "[]", OTA_ASSET_MISSING},
        {"invalid selected asset digest",
         "[" ASSET(900,HIGHEST,3,"uploaded","sha256:bad") "]", OTA_METADATA},
        {"oversized selected asset",
         "[" ASSET(900,HIGHEST,100663297,"uploaded","sha256:" FIXTURE_DIGEST) "]", OTA_METADATA},
        {"zero-sized selected asset",
         "[" ASSET(900,HIGHEST,0,"uploaded","sha256:" FIXTURE_DIGEST) "]", OTA_METADATA},
        {"selected asset upload incomplete",
         "[" ASSET(900,HIGHEST,3,"open","sha256:" FIXTURE_DIGEST) "]", OTA_METADATA},
    };
    for (size_t i = 0; i < sizeof asset_validation / sizeof asset_validation[0]; i++) {
        const struct list_page assets[] = {{.body=asset_validation[i].body}};
        meta.assets = assets;
        meta.asset_pages = 1;
        discover_case(asset_validation[i].name, releases, 1, 0, asset_validation[i].error, &meta, 4, 0);
    }

    static const struct list_page paged[] = {
        {.body="[" VALID_ASSET(900,HIGHEST) "]", .link=LINK_NEXT},
        {.body="[" VALID_ASSET(901,OLDER) "]", .link=LINK_END}
    };
    meta.assets = paged;
    meta.asset_pages = 2;
    discover_case("complete asset enumeration after a match on page one", releases, 1, 0, OTA_OK,
                  &meta, 5, 900);
    static const struct list_page duplicate[] = {
        {.body="[" VALID_ASSET(900,HIGHEST) "]", .link=LINK_NEXT},
        {.body="[" VALID_ASSET(901,HIGHEST) "]"}
    };
    meta.assets = duplicate;
    discover_case("duplicate canonical asset with different IDs across pages", releases, 1, 0,
                  OTA_METADATA, &meta, 5, 0);
    static const struct list_page bad_link[] = {
        {.body="[" VALID_ASSET(900,HIGHEST) "]", .link=LINK_NEXT},
        {.body="[]", .link="Link: <https://ignored.test/>; rel=\"next\r\n"}
    };
    meta.assets = bad_link;
    discover_case("malformed asset Link after a match", releases, 1, 0, OTA_METADATA, &meta, 5, 0);
    static const struct list_page empty_next[] = {
        {.body="[" VALID_ASSET(900,HIGHEST) "]", .link=LINK_NEXT}, {.body="[]"}
    };
    meta.assets = empty_next;
    discover_case("advertised asset page empty", releases, 1, 0, OTA_METADATA, &meta, 5, 0);
    static const struct list_page full[] = {
        {.body="[" VALID_ASSET(900,HIGHEST) "]", .link=LINK_NEXT},
        {.generated=20}, {.generated=20}, {.generated=20}
    };
    meta.assets = full;
    meta.asset_pages = 4;
    discover_case("full fourth asset page without terminal evidence", releases, 1, 0,
                  OTA_METADATA, &meta, 7, 0);
    static const struct list_page continued[] = {
        {.body="[" VALID_ASSET(900,HIGHEST) "]", .link=LINK_NEXT},
        {.generated=20}, {.generated=20},
        {.body="[" VALID_ASSET(901,OLDER) "]", .link=LINK_NEXT}
    };
    meta.assets = continued;
    discover_case("fourth asset page advertises continuation", releases, 1, 0,
                  OTA_METADATA, &meta, 7, 0);

    meta.assets = paged;
    meta.asset_pages = 2;
    expire_at_request = 3;
    discover_case("deadline during tag revalidation", releases, 1, 0, OTA_NETWORK, &meta, 3, 0);
    expire_at_request = 4;
    discover_case("deadline during nonterminal asset page", releases, 1, 0, OTA_NETWORK, &meta, 4, 0);
    expire_at_request = 5;
    discover_case("deadline during terminal asset page", releases, 1, 0, OTA_NETWORK, &meta, 5, 0);

    static const struct list_page max_releases[] = {
        {.generated=20}, {.generated=20}, {.generated=20}, {.generated=20}, {.body="[]"}
    };
    static const struct list_page max_assets[] = {
        {.generated=20}, {.generated=20}, {.generated=20},
        {.body="[" VALID_ASSET(900,"r0000000419-test") "]"}
    };
    meta = (struct discovery_metadata_fixture){.id=419, .tag="r0000000419-test",
                                                .assets=max_assets, .asset_pages=4};
    discover_case("11-request success with mode-specific credential handling", max_releases, 5, 0,
                  OTA_OK, &meta, 11, 900);
#undef OLDER
#undef HIGHEST
}

int main(void)
{
    assert(ota_tag("r0000000004-test") && !ota_tag("ab106-transport-probe") &&
           !ota_tag("r0000000000-test") && !ota_tag("r0000000004-../test"));
    assert(ota_redirect("https://" OTA_CDN "/test?q=x"));
    assert(!ota_redirect("http://" OTA_CDN "/test") &&
           !ota_redirect("https://" OTA_CDN ":443/test") &&
           !ota_redirect("https://name@" OTA_CDN "/test"));
    struct sockaddr_in address={.sin_family=AF_INET,.sin_port=htons(443)};
    assert(inet_pton(AF_INET,"140.82.116.3",&address.sin_addr)==1 &&
           ota_public((struct sockaddr *)&address,sizeof address));
    const char *blocked[]={"127.0.0.1","100.64.0.4","192.168.0.1","10.0.0.1","169.254.1.0","224.0.0.1"};
    for(unsigned i=0;i<sizeof blocked/sizeof blocked[0];i++)
        assert(inet_pton(AF_INET,blocked[i],&address.sin_addr)==1 &&
                !ota_public((struct sockaddr *)&address,sizeof address));
    char deep[80];
    memset(deep,'[',39);
    memset(deep+39,']',39);
    char oversized[OTA_JSON+1];
    memset(oversized,' ',sizeof oversized);
    uint64_t seen[80]={0};
    size_t count=0;
    struct ota_result selection={0};
    const char *tag="r0000000004-test";
    assert(!ota_assets(deep,78,tag,&selection,seen,&count));
    assert(!ota_assets(oversized,sizeof oversized,tag,&selection,seen,&count));
    const char *asset="[{\"id\":1,\"name\":\"unrelated\"}]";
    assert(ota_assets(asset,strlen(asset),tag,&selection,seen,&count));
    assert(!ota_assets(asset,strlen(asset),tag,&selection,seen,&count));
    repository_limits();
    socket_types();
    fixture("direct",OTA_OK,false);
    fixture("pages",OTA_OK,false);
    fixture("exhausted",OTA_METADATA,true);
    fixture("redirect",OTA_OK,false);
    fixture("inspect",OTA_OK,true);
    fixture("hostile",OTA_METADATA,false);
    fixture("duplicate",OTA_METADATA,true);
    fixture("pre",OTA_METADATA,true);
    fixture("missing",OTA_NO_UPDATE,true);
    fixture("truncated",OTA_METADATA,false);
    fixture("overflow",OTA_METADATA,false);
    fixture("length",OTA_METADATA,false);
    fixture("http-auth",OTA_AUTH,true);
    fixture("wrong-id",OTA_METADATA,true);
    fixture("wrong-visibility",OTA_METADATA,true);
    fixture("token",OTA_PUBLIC?OTA_OK:OTA_AUTH,true);
    fixture("tls",OTA_TLS,true);
    fixture("rate",OTA_RATE,true);
    fixture("timeout",OTA_NETWORK,false);
    puts("PASS: 19 explicit-tag cases, API and CDN headers, visibility, credentials and no fallback");
    discovery();
    metadata_discovery();
}
