/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Independent, best-effort evidence. No diagnostic result is used by BBAB. */
#define DIAGNOSTIC "trial-diagnostic"
#define DIAG_TEMP ".trial-diagnostic.new"
#define DIAG_LIMIT 384
#define DIAG_STATE "var/lib/state/brickby-ab/" INTEGRATED

struct trial_diagnostic {
    char boot[37];
    const char *milestone;
    const char *event;
    const char *terminal;
    uint64_t at, last_feed;
    int detail, poll_flags;
};

static void diag_event(struct trial_diagnostic *diag,const char *event,int detail,int flags)
{
    diag->event=event;
    diag->detail=detail;
    diag->poll_flags=flags;
    diag->at=monotonic_ns();
}

static int diag_encode(char out[DIAG_LIMIT],const struct trial_diagnostic *d,const struct state *s)
{
    if(!valid_boot_id(d->boot) || !valid_id(s->id) || !slot(s->trial)) return 0;
    int size=snprintf(out,DIAG_LIMIT,
        "BBDIAG1\t%s\t%09u\t%c\t%s\t%s\t%s\t%s\t%" PRIu64 "\t%" PRIu64 "\t%d\t%d\n",
        d->boot,s->gen,s->trial,s->id,d->milestone,d->event,d->terminal,
        d->at,d->last_feed,d->detail,d->poll_flags);
    return size>0 && size<DIAG_LIMIT ? size : 0;
}

/* Production calls this only in the disposable I/O child. */
static int diag_store(int dir,const char *record,size_t size)
{
    if(!size || size>=DIAG_LIMIT || record[size-1]!='\n') return 0;
    if(unlinkat(dir,DIAG_TEMP,0)<0 && errno!=ENOENT) return 0;
    int fd=openat(dir,DIAG_TEMP,O_WRONLY|O_CREAT|O_EXCL|O_NOFOLLOW|O_CLOEXEC,0600);
    if(fd<0) return 0;
    int ok=write(fd,record,size)==(ssize_t)size && fsync(fd)==0;
    if(close(fd)<0) ok=0;
    if(ok && renameat(dir,DIAG_TEMP,dir,DIAGNOSTIC)==0) return fsync(dir)==0;
    (void)unlinkat(dir,DIAG_TEMP,0);
    return 0;
}

static int diag_directory(int procfd)
{
    int root=openat(procfd,"1/root",O_RDONLY|O_DIRECTORY|O_CLOEXEC);
    if(root<0) return -1;
    dev_t p4;
    struct stat st;
    int dir=-1;
    if(block_at(root,"dev/mmcblk0p4",&p4) && fstatat(root,"var/lib/state",&st,0)==0
       && st.st_dev==p4) {
        dir=openat(root,DIAG_STATE,O_RDONLY|O_DIRECTORY|O_NOFOLLOW|O_CLOEXEC);
        if(dir>=0 && (fstat(dir,&st)<0 || st.st_dev!=p4)) {close(dir); dir=-1;}
    }
    close(root);
    return dir;
}

static int diag_reap_children(void)
{
    /* Only the trial supervisor uses this disposition. Its only child is the
     * disposable writer, and neither confirmation nor shutdown waits for it. */
    struct sigaction reap={.sa_handler=SIG_IGN};
    return sigaction(SIGCHLD,&reap,NULL)==0;
}

static int diag_writer(int procfd,const int *discard,size_t count)
{
    int sockets[2];
    if(socketpair(AF_UNIX,SOCK_SEQPACKET|SOCK_CLOEXEC,0,sockets)<0) return -1;
    pid_t pid=fork();
    if(pid==0) {
        close(sockets[0]);
        for(size_t i=0;i<count;i++) if(discard[i]>=0) close(discard[i]);
        /* The supervisor handles SIGTERM to preserve watchdog ownership. The
         * disposable writer should terminate on normal shutdown instead. */
        struct sigaction terminate={.sa_handler=SIG_DFL};
        if(sigaction(SIGTERM,&terminate,NULL)<0) _exit(1);
        char record[DIAG_LIMIT];
        for(unsigned i=0;i<2;i++) {
            ssize_t size=recv(sockets[1],record,sizeof record,MSG_TRUNC);
            if(size<=0 || size>=DIAG_LIMIT) break;
            int dir=diag_directory(procfd);
            if(dir<0) break;
            (void)diag_store(dir,record,(size_t)size);
            close(dir);
        }
        _exit(0);
    }
    close(sockets[1]);
    if(pid<0) {close(sockets[0]); return -1;}
    return sockets[0];
}

static int diag_send(int fd,const struct trial_diagnostic *d,const struct state *s)
{
    char record[DIAG_LIMIT];
    int size=fd<0 ? 0 : diag_encode(record,d,s);
    return size && send(fd,record,(size_t)size,MSG_DONTWAIT|MSG_NOSIGNAL)==size;
}
