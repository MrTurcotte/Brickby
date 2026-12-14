/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Host sandbox adapter. Use real packet markers when permitted. */
#define _GNU_SOURCE
#include <assert.h>
#include <errno.h>
#include <stdbool.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>

static struct stat marked;
bool ota_test_mock_passcred;
int __real_setsockopt(int,int,int,const void *,socklen_t);
ssize_t __real_recvmsg(int,struct msghdr *,int);

int __wrap_setsockopt(int fd,int level,int option,const void *value,socklen_t size)
{
    int rc=__real_setsockopt(fd,level,option,value,size);
    if(level!=SOL_SOCKET || option!=SO_PASSCRED) return rc;
    ota_test_mock_passcred=rc<0 && errno==EPERM;
    if(!ota_test_mock_passcred) return rc;
    assert(size==sizeof(int) && *(const int *)value==1 && fstat(fd,&marked)==0);
    return 0;
}

ssize_t __wrap_recvmsg(int fd,struct msghdr *message,int flags)
{
    struct stat st;
    if(!ota_test_mock_passcred || fstat(fd,&st)<0 ||
       st.st_dev!=marked.st_dev || st.st_ino!=marked.st_ino)
        return __real_recvmsg(fd,message,flags);
    size_t space=CMSG_SPACE(sizeof(struct ucred));
    assert(message->msg_controllen>=space && (flags&MSG_CMSG_CLOEXEC));
    message->msg_controllen-=space;
    ssize_t length=__real_recvmsg(fd,message,flags);
    if(length<=0) return length;
    unsigned char *data=message->msg_control;
    memmove(data+space,data,message->msg_controllen);
    memset(data,0,space);
    message->msg_controllen+=space;
    struct cmsghdr *credentials=CMSG_FIRSTHDR(message);
    credentials->cmsg_level=SOL_SOCKET;
    credentials->cmsg_type=SCM_CREDENTIALS;
    credentials->cmsg_len=CMSG_LEN(sizeof(struct ucred));
    /* The empty-packet fixture sends a sentinel on this simulated path so
     * that EOF and an intentionally empty packet remain distinguishable. */
    if(length==1 && *(const char *)message->msg_iov[0].iov_base==0) return 0;
    return length;
}
