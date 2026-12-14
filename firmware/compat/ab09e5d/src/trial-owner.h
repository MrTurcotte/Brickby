/* SPDX-License-Identifier: GPL-3.0-or-later */
#include <inttypes.h>
#include <poll.h>
#include <sys/socket.h>
#include <sys/sysmacros.h>
#include <sys/un.h>
#include <linux/random.h>

#define TRIAL_ENDPOINT "brickby-trial-v1"
#define NATIVE_APP "usr/share/tortos/card/Brickby/"
#define HEALTH_PACKET 256

static uint64_t monotonic_ns(void)
{
    struct timespec now;
    return clock_gettime(CLOCK_MONOTONIC,&now)==0 ?
        (uint64_t)now.tv_sec*UINT64_C(1000000000)+now.tv_nsec : 0;
}

static int trial_listener(void)
{
    struct sockaddr_un addr={.sun_family=AF_UNIX,.sun_path="\0" TRIAL_ENDPOINT};
    int fd=socket(AF_UNIX,SOCK_SEQPACKET|SOCK_NONBLOCK|SOCK_CLOEXEC,0);
    if(fd<0) return -1;
    if(bind(fd,(struct sockaddr *)&addr,offsetof(struct sockaddr_un,sun_path)+sizeof TRIAL_ENDPOINT)<0 ||
       listen(fd,4)<0) {
        int error=errno;
        close(fd);
        errno=error;
        return -1;
    }
    return fd;
}

/* The child must call listen itself. Unix peer credentials are fixed at
 * listen(), before accept(), and must identify the watchdog owner. */
static int announce_trial_listener(int ready)
{
    int listener=trial_listener();
    if(listener>=0 && write(ready,"R",1)!=1) {
        close(listener);
        listener=-1;
    }
    int error=errno;
    close(ready);
    errno=error;
    return listener;
}

static int await_trial_listener(int ready,uint64_t deadline)
{
    for(;;) {
        uint64_t now=monotonic_ns();
        if(!now || now>=deadline) return 0;
        struct pollfd event={ready,POLLIN,0};
        int rc=poll(&event,1,(int)((deadline-now+999999)/1000000));
        if(rc<0 && errno==EINTR) continue;
        char reply;
        /* POLLHUP may accompany the readiness byte. */
        if(rc<=0 || !(event.revents&POLLIN) || read(ready,&reply,1)!=1 || reply!='R')
            return 0;
        now=monotonic_ns();
        return now && now<deadline;
    }
}

static int read_text(int dir,const char *name,char *buf,size_t cap)
{
    int fd=openat(dir,name,O_RDONLY|O_NONBLOCK|O_CLOEXEC|O_NOFOLLOW);
    if(fd<0) return 0;
    size_t used=0;
    while(used<cap) {
        ssize_t n=read(fd,buf+used,cap-used);
        if(n<0) {close(fd); return 0;}
        if(!n) break;
        used+=(size_t)n;
    }
    close(fd);
    if(!used || used==cap || memchr(buf,0,used)) return 0;
    buf[used]=0;
    return 1;
}

static int read_boot_id(int procfd,char boot[37])
{
    char id[40];
    if(!read_text(procfd,"sys/kernel/random/boot_id",id,sizeof id) ||
       strlen(id)!=37 || id[36]!='\n') return 0;
    memcpy(boot,id,36); boot[36]=0;
    return 1;
}

static int boot_nonce(int procfd,char boot[37],char nonce[65],int *error)
{
    if(!read_boot_id(procfd,boot)) { *error=0; return 0; }
    unsigned char bytes[32];
    const char hex[]="0123456789abcdef";
    /* The pinned 4.9 kernel provides getrandom. Do not wait for entropy. */
    long size=syscall(SYS_getrandom,bytes,sizeof bytes,GRND_NONBLOCK);
    if(size!=sizeof bytes) { *error=size<0 ? errno : 0; return 0; }
    for(size_t i=0;i<sizeof bytes;i++) {
        nonce[i*2]=hex[bytes[i]>>4];
        nonce[i*2+1]=hex[bytes[i]&15];
    }
    nonce[64]=0;
    return 1;
}

static int same_object(int left,const char *a,int right,const char *b)
{
    struct stat x,y;
    return fstatat(left,a,&x,0)==0 && fstatat(right,b,&y,0)==0 &&
           x.st_dev==y.st_dev && x.st_ino==y.st_ino;
}

static uint64_t start_time(int process)
{
    char text[2048];
    if(!read_text(process,"stat",text,sizeof text)) return 0;
    char *field=strrchr(text,')');
    if(!field || field[1]!=' ') return 0;
    for(int number=3;number<22;number++) {
        field=strchr(field+1,' ');
        if(!field || !field[1]) return 0;
    }
    /* The loop starts on ')' and the first space precedes field 3. */
    field=strchr(field+1,' ');
    if(!field) return 0;
    char *end;
    errno=0;
    uint64_t value=strtoull(field+1,&end,10);
    return !errno && end>field+1 && *end==' ' ? value : 0;
}

static int process_fd(int procfd,pid_t pid)
{
    char number[32];
    if(pid<=1) return -1;
    snprintf(number,sizeof number,"%ld",(long)pid);
    return openat(procfd,number,O_RDONLY|O_DIRECTORY|O_NOFOLLOW|O_CLOEXEC);
}

static int process_matches(int procfd,int process,int root,const char *exe,
                           uint64_t start,uid_t uid,gid_t gid)
{
    char text[8192];
    if(!start || start_time(process)!=start ||
       !same_object(process,"exe",root,exe) ||
       !same_object(process,"root",procfd,"1/root") ||
       !same_object(process,"ns/mnt",procfd,"1/ns/mnt") ||
       !read_text(process,"status",text,sizeof text)) return 0;
    char *user=strstr(text,"\nUid:"), *group=strstr(text,"\nGid:");
    unsigned ur,ue,gr,ge;
    return user && group && sscanf(user,"\nUid: %u %u",&ur,&ue)==2 &&
           sscanf(group,"\nGid: %u %u",&gr,&ge)==2 &&
           ur==uid && ue==uid && gr==gid && ge==gid;
}

static int block_at(int root,const char *name,dev_t *device)
{
    struct stat st;
    if(fstatat(root,name,&st,AT_SYMLINK_NOFOLLOW)<0 || !S_ISBLK(st.st_mode)) return 0;
    *device=st.st_rdev;
    return 1;
}

static int mount_option(const char *options,const char *name)
{
    size_t size=strlen(name);
    for(const char *p=options;p && *p;) {
        const char *end=strchr(p,',');
        if((end?(size_t)(end-p):strlen(p))==size && !memcmp(p,name,size)) return 1;
        p=end?end+1:NULL;
    }
    return 0;
}

static int trial_mounts(FILE *stream,const dev_t devices[3])
{
    static const char *paths[]={"/","/var/lib/state","/mnt/SDCARD"};
    static const char *types[]={"squashfs","ext4","exfat"};
    char line[4096], source[256], point[256], options[256], type[32], super[256];
    unsigned seen=0;
    for(unsigned count=0;fgets(line,sizeof line,stream);count++) {
        unsigned maj,min;
        if(count>=256 || !strchr(line,'\n')) return 0;
        if(sscanf(line,"%*u %*u %u:%u %255s %255s %255s",&maj,&min,source,point,options)!=5)
            return 0;
        for(unsigned i=0;i<3;i++) if(eq(point,paths[i])) {
            char *separator=strstr(line," - ");
            const char *mode=i?"rw":"ro";
            if((seen & (1U<<i)) || !eq(source,"/") || makedev(maj,min)!=devices[i] ||
               !separator || sscanf(separator+3,"%31s %*255s %255s",type,super)!=2 ||
               !eq(type,types[i]) || !mount_option(options,mode) || !mount_option(super,mode) ||
               (i==1 && (!mount_option(options,"nosuid") || !mount_option(options,"nodev"))))
                return 0;
            seen|=1U<<i;
        }
    }
    return !ferror(stream) && seen==7;
}

static int partname(int root,const char *node,const char *name)
{
    char path[96], text[1024], field[96];
    snprintf(path,sizeof path,"sys/class/block/%s/uevent",node);
    snprintf(field,sizeof field,"\nPARTNAME=%s\n",name);
    return read_text(root,path,text,sizeof text) && strstr(text,field)!=NULL;
}

static int validate_root(int procfd,int root,const struct state *s)
{
    dev_t devices[3];
    char text[160], expected[160];
    struct stat st;
    if(!partname(root,s->trial=='A'?"mmcblk0p2":"mmcblk0p3",
                 s->trial=='A'?ROOT_LABEL:ROOT_B_LABEL) ||
       !partname(root,"mmcblk0p4",STATE_LABEL) || !partname(root,"mmcblk0p5",GAMES_LABEL) ||
       !block_at(root,s->trial=='A'?"dev/mmcblk0p2":"dev/mmcblk0p3",&devices[0]) ||
       !block_at(root,"dev/mmcblk0p4",&devices[1]) || !block_at(root,"dev/mmcblk0p5",&devices[2]) ||
       fstat(root,&st)<0 || st.st_dev!=devices[0] ||
       fstatat(root,"var/lib/state",&st,0)<0 || st.st_dev!=devices[1] ||
       fstatat(root,"mnt/SDCARD",&st,0)<0 || st.st_dev!=devices[2]) return 0;
    snprintf(expected,sizeof expected,"%s\n",s->expected.version);
    if(!read_text(root,NATIVE_APP "VERSION",text,sizeof text) || !eq(text,expected)) return 0;
    snprintf(expected,sizeof expected,"%s\n",s->expected.payload);
    if(!read_text(root,NATIVE_APP "PAYLOAD-ID",text,sizeof text) || !eq(text,expected)) return 0;
    int fd=openat(procfd,"1/mountinfo",O_RDONLY|O_CLOEXEC);
    if(fd<0) return 0;
    FILE *stream=fdopen(fd,"r");
    if(!stream) {close(fd); return 0;}
    int ok=trial_mounts(stream,devices);
    fclose(stream);
    return ok;
}

static int peer_packet(const char *packet,size_t size,const char *nonce,
                       struct ucred *peer,uint64_t *start)
{
    char input[HEALTH_PACKET], encoded[HEALTH_PACKET], seen[65];
    char pid_text[10], uid_text[11], gid_text[11], ticks_text[21];
    if(!size || size>=sizeof input || memchr(packet,0,size)) return 0;
    memcpy(input,packet,size); input[size]=0;
    if(sscanf(input,"BBPE1\t%64s\t%9[0-9]\t%10[0-9]\t%10[0-9]\t%20[0-9]",
              seen,pid_text,uid_text,gid_text,ticks_text)!=5 || !eq(seen,nonce)) return 0;
    unsigned long id=strtoul(pid_text,NULL,10);
    unsigned long long uid=strtoull(uid_text,NULL,10), gid=strtoull(gid_text,NULL,10);
    errno=0;
    uint64_t ticks=strtoull(ticks_text,NULL,10);
    if(errno || id<=1 || uid>UINT32_MAX || gid>UINT32_MAX || !ticks) return 0;
    int length=snprintf(encoded,sizeof encoded,"BBPE1\t%s\t%u\t%u\t%u\t%" PRIu64 "\n",seen,(unsigned)id,(unsigned)uid,(unsigned)gid,ticks);
    if(length!=(int)size || memcmp(packet,encoded,size)) return 0;
    *peer=(struct ucred){.pid=(pid_t)id,.uid=uid,.gid=gid};
    *start=ticks;
    return 1;
}

static int receive_packet(int fd,char packet[HEALTH_PACKET],const char **failure,int *error)
{
    ssize_t size=recv(fd,packet,HEALTH_PACKET,MSG_DONTWAIT|MSG_TRUNC);
    if(size<0 && (errno==EINTR || errno==EAGAIN)) return 0;
    if(size>0 && size<HEALTH_PACKET) return (int)size;
    *failure=size<0 ? "peer-receive" : size==0 ? "peer-eof" : "malformed-response";
    *error=size<0 ? errno : 0;
    return -1;
}

static int send_packet(int fd,const char *packet,int size)
{
    return size>0 && size<HEALTH_PACKET &&
           send(fd,packet,(size_t)size,MSG_DONTWAIT|MSG_NOSIGNAL)==size;
}
