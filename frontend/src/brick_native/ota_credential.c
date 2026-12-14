/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#include "ota_credential.h"
#include <fcntl.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/prctl.h>
#include <unistd.h>

/* Match Plastron transport.c's bounded, LF-terminated fine-grained PAT.
 * Room for one extra character ensures an overlong edit is rejected. */
enum { PAT_MAX = 256, EDIT_BYTES = PAT_MAX + 2 };

enum ota_credential_result ota_credential_prompt(bool (*edit)(char *,int,void *),
                                                 void (*submit)(int,void *),void *context)
{
    enum ota_credential_result result=OTA_CREDENTIAL_UNAVAILABLE;
    int channel[2]={-1,-1};
    int dumpable=prctl(PR_GET_DUMPABLE,0,0,0,0);
    if ((dumpable!=0 && dumpable!=1) || prctl(PR_SET_DUMPABLE,0,0,0,0)<0) return result;

    char *text=mmap(NULL,EDIT_BYTES,PROT_READ|PROT_WRITE,MAP_PRIVATE|MAP_ANONYMOUS,-1,0);
    if (text==MAP_FAILED) goto restore_dumpable;
    if (mlock(text,EDIT_BYTES)<0 || madvise(text,EDIT_BYTES,MADV_DONTDUMP)<0 ||
        madvise(text,EDIT_BYTES,MADV_DONTFORK)<0) goto erase;
    if (!edit(text,EDIT_BYTES,context)) {
        result=OTA_CREDENTIAL_CANCELLED;
        goto erase;
    }

    static const char prefix[]="github_pat_";
    size_t length=strnlen(text,EDIT_BYTES);
    if (length<=sizeof prefix-1 || length>PAT_MAX || memcmp(text,prefix,sizeof prefix-1) ||
        strspn(text,"abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_")!=length) {
        result=OTA_CREDENTIAL_INVALID;
        goto erase;
    }
    /* Single record within PIPE_BUF, with both ends closed on any failure. */
    if (pipe2(channel,O_CLOEXEC|O_NONBLOCK)<0 || channel[0]<3 || channel[1]<3) goto erase;
    text[length]='\n';
    if (write(channel[1],text,length+1)==(ssize_t)(length+1)) result=OTA_CREDENTIAL_SUBMITTED;
erase:
    explicit_bzero(text,EDIT_BYTES);
    munmap(text,EDIT_BYTES);
    if (channel[1]>=0) close(channel[1]);
    if (result==OTA_CREDENTIAL_SUBMITTED) submit(channel[0],context);
    if (channel[0]>=0) close(channel[0]);
restore_dumpable:
    if (dumpable==1) prctl(PR_SET_DUMPABLE,1,0,0,0);
    return result;
}
