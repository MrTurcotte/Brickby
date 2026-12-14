/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "ota.h"
#include <arpa/inet.h>
#include <curl/curl.h>
#include <limits.h>
#include <string.h>
#include <stdio.h>

bool ota_tag(const char *s)
{
    size_t n=strlen(s);
    return n>=13 && n<=64 && s[0]=='r' && s[11]=='-' &&
        strspn(s+1,"0123456789")==10 && strspn(s+1,"0")<10 &&
        strspn(s+12,"abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789._-")==n-12;
}

bool ota_hex(const char *s)
{
    return strlen(s)==64 && strspn(s,"0123456789abcdef")==64;
}

bool ota_public(const struct sockaddr *addr,socklen_t len)
{
    if(addr->sa_family==AF_INET && len>=sizeof(struct sockaddr_in)) {
        uint32_t x=ntohl(((const struct sockaddr_in *)addr)->sin_addr.s_addr);
        if(ntohs(((const struct sockaddr_in *)addr)->sin_port)!=443) return false;
        unsigned a=x>>24,b=(x>>16)&255,c=(x>>8)&255;
        return a!=0 && a!=10 && a!=127 && a<224 && !(a==100 && b>=64 && b<=127) &&
            !(a==169 && b==254) && !(a==172 && b>=16 && b<=31) &&
            !(a==192 && (b==168 || (b==0 && (c==0 || c==2)) || (b==88 && c==99))) &&
            !(a==198 && (b==18 || b==19 || (b==51 && c==100))) &&
            !(a==203 && b==0 && c==113);
    }
    if(addr->sa_family==AF_INET6 && len>=sizeof(struct sockaddr_in6)) {
        const struct sockaddr_in6 *v=(const struct sockaddr_in6 *)addr;
        const unsigned char *a=v->sin6_addr.s6_addr;
        return ntohs(v->sin6_port)==443 && !v->sin6_scope_id && (a[0]&0xe0)==0x20 &&
            !(a[0]==0x20 && (a[1]==2 || (a[1]==1 && (a[2]<2 || (a[2]==0x0d && a[3]==0xb8))))) &&
            !(a[0]==0x3f && a[1]==0xff);
    }
    return false;
}

bool ota_redirect(const char *url)
{
    const char prefix[]="https://" OTA_CDN "/";
    size_t n=strlen(url);
    if(n<=sizeof prefix-1 || n>4096 || strncmp(url,prefix,sizeof prefix-1)) return false;
    for(size_t i=0;i<n;i++)
        if((unsigned char)url[i]<=32 || (unsigned char)url[i]>=127 || url[i]=='#' || url[i]=='\\')
            return false;
    return true;
}

/* Bounded span parser. GitHub object keys in this interface are ASCII;
 * reject escaped/non-ASCII keys, avoiding multiple representations. */
struct span { const char *b,*e; };
struct parser { const char *p,*e; unsigned nodes; };
struct key_span { uint16_t offset,length; };
enum { MAX_OBJECT_MEMBERS=128 };
_Static_assert(OTA_JSON-1 <= UINT16_MAX,"JSON key offsets must fit");

static void whitespace(struct parser *p)
{
    while(p->p<p->e && strchr(" \t\r\n",*p->p) && *p->p) p->p++;
}

static bool literal(struct span v,const char *s)
{
    size_t n=strlen(s);
    return (size_t)(v.e-v.b)==n && !memcmp(v.b,s,n);
}

static bool string(struct parser *p,bool key)
{
    if(p->p==p->e || *p->p++!='"') return false;
    while(p->p<p->e) {
        unsigned char c=(unsigned char)*p->p++;
        if(c=='"') return true;
        if(c<32 || (key && c>=127)) return false;
        if(c=='\\') {
            if(key || p->p==p->e) return false;
            c=(unsigned char)*p->p++;
            if(c=='u') {
                for(unsigned i=0;i<4;i++)
                    if(p->p==p->e || !*p->p || !strchr("0123456789abcdefABCDEF",*p->p++)) return false;
            } else if(!c || !strchr("\"\\/bfnrt",c)) return false;
        }
    }
    return false;
}

static bool number(struct parser *p)
{
    if(p->p<p->e && *p->p=='-') p->p++;
    const char *start=p->p;
    while(p->p<p->e && *p->p>='0' && *p->p<='9') p->p++;
    if(p->p==start || (*start=='0' && p->p-start>1)) return false;
    if(p->p<p->e && *p->p=='.') {
        start=++p->p;
        while(p->p<p->e && *p->p>='0' && *p->p<='9') p->p++;
        if(start==p->p) return false;
    }
    if(p->p<p->e && (*p->p=='e' || *p->p=='E')) {
        p->p++;
        if(p->p<p->e && (*p->p=='-' || *p->p=='+')) p->p++;
        start=p->p;
        while(p->p<p->e && *p->p>='0' && *p->p<='9') p->p++;
        if(start==p->p) return false;
    }
    return true;
}

static bool value(struct parser *p,unsigned depth)
{
    whitespace(p);
    if(p->p==p->e || depth>16 || ++p->nodes>12000) return false;
    char c=*p->p;
    if(c=='"') return string(p,false);
    if(c=='t' || c=='f' || c=='n') {
        const char *s=c=='t'?"true":c=='f'?"false":"null";
        size_t n=strlen(s);
        if((size_t)(p->e-p->p)<n || memcmp(p->p,s,n)) return false;
        p->p+=n;
        return true;
    }
    if(c!='{' && c!='[') return number(p);
    char end=c=='{'?'}':']';
    struct key_span keys[MAX_OBJECT_MEMBERS];
    const char *object=p->p;
    unsigned count=0;
    p->p++;
    whitespace(p);
    if(p->p<p->e && *p->p==end) {p->p++; return true;}
    while(p->p<p->e) {
        if(c=='{') {
            if(count==MAX_OBJECT_MEMBERS) return false;
            const char *key=p->p;
            if(!string(p,true)) return false;
            size_t n=(size_t)(p->p-key);
            for(unsigned i=0;i<count;i++)
                if(keys[i].length==n && !memcmp(key,object+keys[i].offset,n)) return false;
            keys[count++]=(struct key_span){(uint16_t)(key-object),(uint16_t)n};
            whitespace(p);
            if(p->p==p->e || *p->p++!=':') return false;
        }
        if(!value(p,depth+1)) return false;
        whitespace(p);
        if(p->p==p->e) return false;
        if(*p->p==end) {p->p++; return true;}
        if(*p->p++!=',') return false;
        whitespace(p);
    }
    return false;
}

static const char empty[]="";

static struct span member(struct span object,const char *name)
{
    if(object.b==object.e || *object.b!='{') return (struct span){empty,empty};
    struct parser p={object.b+1,object.e,0};
    size_t n=strlen(name);
    whitespace(&p);
    while(p.p<p.e && *p.p!='}') {
        const char *key=p.p+1;
        if(!string(&p,true)) break;
        size_t k=(size_t)(p.p-key-1);
        whitespace(&p);
        if(p.p==p.e || *p.p++!=':') break;
        whitespace(&p);
        const char *start=p.p;
        if(!value(&p,0)) break;
        if(k==n && !memcmp(key,name,n)) return (struct span){start,p.p};
        whitespace(&p);
        if(p.p==p.e || *p.p++!=',') break;
        whitespace(&p);
    }
    return (struct span){empty,empty};
}

static bool text(struct span v,char *out,size_t cap)
{
    size_t n=(size_t)(v.e-v.b);
    if(n<2 || *v.b!='"' || v.e[-1]!='"' || n-1>cap ||
       memchr(v.b+1,'\\',n-2) || memchr(v.b+1,0,n-2)) return false;
    memcpy(out,v.b+1,n-2);
    out[n-2]=0;
    return true;
}

static bool integer(struct span v,uint64_t *out)
{
    *out=0;
    for(const char *p=v.b;p<v.e;p++) {
        if(*p<'0' || *p>'9' || *out>(UINT64_MAX-(unsigned)(*p-'0'))/10) return false;
        *out=*out*10+(unsigned)(*p-'0');
    }
    return *out!=0;
}

static bool root(const char *s,size_t n,char start,struct span *out)
{
    if(!n || n>OTA_JSON || memchr(s,0,n)) return false;
    struct parser p={s,s+n,0};
    whitespace(&p);
    if(p.p==p.e || *p.p!=start) return false;
    out->b=p.p;
    if(!value(&p,0)) return false;
    out->e=p.p;
    whitespace(&p);
    return p.p==p.e;
}

bool ota_repository(const char *s,size_t n)
{
    struct span v;
    char name[80];
    uint64_t id;
    return root(s,n,'{',&v) && integer(member(v,"id"),&id) && id==1485037244 &&
        text(member(v,"full_name"),name,sizeof name) && !strcmp(name,"MrTurcotte/brickby-releases") &&
        literal(member(v,"private"),OTA_PUBLIC?"false":"true") &&
        literal(member(v,"visibility"),OTA_PUBLIC?"\"public\"":"\"private\"");
}

bool ota_release(const char *s,size_t n,const char *tag,uint64_t *id)
{
    struct span v;
    char name[65], published[40];
    return root(s,n,'{',&v) && integer(member(v,"id"),id) &&
        text(member(v,"tag_name"),name,sizeof name) && !strcmp(tag,name) &&
        literal(member(v,"draft"),"false") && literal(member(v,"prerelease"),"false") &&
        text(member(v,"published_at"),published,sizeof published) && *published;
}

bool ota_assets(const char *s,size_t n,const char *tag,struct ota_result *r,
                uint64_t *seen,size_t *count)
{
    struct span v;
    char expected[100];
    snprintf(expected,sizeof expected,"brick-ab-v1-%s.bbup",tag);
    if(!root(s,n,'[',&v)) return false;
    struct parser p={v.b+1,v.e,0};
    whitespace(&p);
    while(p.p<p.e && *p.p!=']') {
        const char *start=p.p;
        if(!value(&p,0)) return false;
        struct span asset={start,p.p};
        uint64_t id;
        char name[256];
        if(*count==80 || !integer(member(asset,"id"),&id) ||
           !text(member(asset,"name"),name,sizeof name)) return false;
        for(size_t i=0;i<*count;i++) if(seen[i]==id) return false;
        seen[(*count)++]=id;
        if(!strcmp(name,expected)) {
            char digest[72];
            if(r->id || !literal(member(asset,"state"),"\"uploaded\"") ||
               !integer(member(asset,"size"),&r->size) || r->size>OTA_CAP ||
               !text(member(asset,"digest"),digest,sizeof digest) ||
               strncmp(digest,"sha256:",7) || !ota_hex(digest+7)) return false;
            r->id=id;
            memcpy(r->digest,digest+7,65);
        }
        whitespace(&p);
        if(*p.p!=',') break;
        p.p++;
        whitespace(&p);
    }
    return true;
}

/* Discover candidates only. Installation authority remains with BBUP. */
bool ota_release_page(const char *s, size_t n,
                      struct ota_release_scan *scan, size_t *page_count)
{
    if (!scan || !page_count || scan->count > OTA_RELEASE_LIMIT)
        return false;

    struct span v;
    if (!root(s, n, '[', &v)) return false;

    /* A malformed page must not partially change the selection. */
    struct ota_release_scan next = *scan;
    struct parser p = {v.b + 1, v.e, 0};
    size_t entries = 0;
    whitespace(&p);

    while (p.p < p.e && *p.p != ']') {
        if (entries == OTA_RELEASE_PAGE_LIMIT ||
            next.count == OTA_RELEASE_LIMIT)
            return false;

        const char *start = p.p;
        if (!value(&p, 0)) return false;

        struct span release = {start, p.p};
        uint64_t id;
        char tag[256], published[40];

        if (!integer(member(release, "id"), &id) ||
            !text(member(release, "tag_name"), tag, sizeof tag))
            return false;

        struct span draft = member(release, "draft");
        struct span pre = member(release, "prerelease");

        if ((!literal(draft, "true") && !literal(draft, "false")) ||
            (!literal(pre, "true") && !literal(pre, "false")))
            return false;

        for (size_t i = 0; i < next.count; i++)
            if (next.ids[i] == id) return false;

        uint64_t order = 0;

        if (literal(draft, "false") &&
            literal(pre, "false") && ota_tag(tag)) {

            if (!text(member(release, "published_at"),
                      published, sizeof published) || !*published)
                return false;

            for (unsigned i = 1; i <= 10; i++)
                order = order * 10 + (unsigned)(tag[i] - '0');

            for (size_t i = 0; i < next.count; i++)
                if (next.orders[i] == order) return false;

            if (order > next.floor && order > next.best_order) {
                next.best_order = order;
                next.best_id = id;
                memcpy(next.best_tag, tag, strlen(tag) + 1);
            }
        }

        next.ids[next.count] = id;
        next.orders[next.count++] = order;
        entries++;

        whitespace(&p);
        if (p.p >= p.e || *p.p != ',') break;
        p.p++;
        whitespace(&p);
    }

    *scan = next;
    *page_count = entries;
    return true;
}
