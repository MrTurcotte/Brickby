/* SPDX-License-Identifier: GPL-3.0-or-later */
#define main rootswitch_main
#include "../src/rootswitch.c"
#undef main
#include <assert.h>

#define HEX "0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef"
#define BOOT "01234567-89ab-cdef-0123-456789abcdef"

static void mounts(void)
{
    char ok[] =
        "1 0 179:3 / / ro - squashfs /dev/root ro\n"
        "2 1 179:4 / /var/lib/state rw,nosuid,nodev - ext4 /dev/mmcblk0p4 rw\n"
        "3 1 179:5 / /mnt/SDCARD rw - exfat /dev/mmcblk0p5 rw\n";
    dev_t disks[]={makedev(179,3),makedev(179,4),makedev(179,5)};
    FILE *stream=fmemopen(ok,strlen(ok),"r");
    assert(stream && trial_mounts(stream,disks));
    fclose(stream);
    disks[0]=makedev(179,2);
    stream=fmemopen(ok,strlen(ok),"r");
    assert(stream && !trial_mounts(stream,disks));
    fclose(stream);
    disks[0]=makedev(179,3);
    memcpy(strstr(ok,"ext4"),"tmpf",4);
    stream=fmemopen(ok,strlen(ok),"r");
    assert(stream && !trial_mounts(stream,disks));
    fclose(stream);
}

static void evidence(void)
{
    char msg[256];
    struct ucred peer;
    uint64_t start;
    int len=snprintf(msg,sizeof msg,"BBPE1\t%s\t42\t0\t0\t8192\n",HEX);
    assert(peer_packet(msg,(size_t)len,HEX,&peer,&start) && peer.pid==42 && !peer.uid && start==8192);
    assert(!peer_packet(msg,(size_t)len-1,HEX,&peer,&start));
    msg[6]='f';
    assert(!peer_packet(msg,(size_t)len,HEX,&peer,&start));
    int proc=open("/proc",O_RDONLY|O_DIRECTORY|O_CLOEXEC);
    assert(proc>=0);
    int self=process_fd(proc,getpid());
    assert(self>=0);
    uint64_t ticks=start_time(self);
    int root=open("/",O_RDONLY|O_DIRECTORY|O_CLOEXEC);
    assert(ticks>0 && root>=0);

    /* Keep the live process under test. Supply PID 1's expected references
     * from a fixture so host users need no access to the real init process. */
    char directory[]="/tmp/brick-test-proc-reference.XXXXXX";
    assert(mkdtemp(directory));
    int reference=open(directory,O_RDONLY|O_DIRECTORY|O_CLOEXEC);
    assert(reference>=0 && mkdirat(reference,"1",0700)==0);
    assert(mkdirat(reference,"1/ns",0700)==0);
    assert(symlinkat("/proc/self/root",reference,"1/root")==0);
    assert(symlinkat("/proc/self/ns/mnt",reference,"1/ns/mnt")==0);
    assert(process_matches(reference,self,root,"proc/self/exe",ticks,getuid(),getgid()));
    assert(!process_matches(reference,self,root,"proc/self/exe",ticks+1,getuid(),getgid()));
    assert(!process_matches(reference,self,root,"proc/self/exe",ticks,getuid()+1,getgid()));
    assert(!process_matches(reference,self,root,"proc/self/status",ticks,getuid(),getgid()));

    assert(unlinkat(reference,"1/root",0)==0);
    assert(symlinkat(directory,reference,"1/root")==0);
    assert(!same_object(self,"root",reference,"1/root"));
    assert(!process_matches(reference,self,root,"proc/self/exe",ticks,getuid(),getgid()));
    assert(unlinkat(reference,"1/root",0)==0);
    assert(symlinkat("/proc/self/root",reference,"1/root")==0);
    assert(same_object(self,"root",reference,"1/root"));
    assert(unlinkat(reference,"1/ns/mnt",0)==0);
    assert(symlinkat("/proc/self/ns/pid",reference,"1/ns/mnt")==0);
    assert(!same_object(self,"ns/mnt",reference,"1/ns/mnt"));
    assert(!process_matches(reference,self,root,"proc/self/exe",ticks,getuid(),getgid()));

    assert(unlinkat(reference,"1/ns/mnt",0)==0 && unlinkat(reference,"1/ns",AT_REMOVEDIR)==0);
    assert(unlinkat(reference,"1/root",0)==0 && unlinkat(reference,"1",AT_REMOVEDIR)==0);
    assert(close(reference)==0 && rmdir(directory)==0);
    close(root);
    close(self);
    close(proc);
}

static void local_packets(void)
{
    int fds[2];
    if(socketpair(AF_UNIX,SOCK_SEQPACKET|SOCK_CLOEXEC,0,fds)<0) {
        assert(errno==EPERM || errno==EACCES);
        puts("SKIP: sandbox denied local SEQPACKET socketpair");
        return;
    }
    char data[HEALTH_PACKET], too_big[HEALTH_PACKET+1]={0};
    const char *failure=NULL;
    int error=0;
    struct ucred peer;
    socklen_t size=sizeof peer;
    if(getsockopt(fds[0],SOL_SOCKET,SO_PEERCRED,&peer,&size)<0) {
        assert(errno==EPERM || errno==EACCES);
        close(fds[0]);
        close(fds[1]);
        puts("SKIP: sandbox denied SEQPACKET peer credentials");
        return;
    }
    assert(size==sizeof peer && peer.pid==getpid() && peer.uid==geteuid());
    assert(send_packet(fds[0],"first\n",6) && send_packet(fds[0],"second\n",7));
    assert(receive_packet(fds[1],data,&failure,&error)==6 && !memcmp(data,"first\n",6));
    assert(receive_packet(fds[1],data,&failure,&error)==7 && !memcmp(data,"second\n",7));
    assert(receive_packet(fds[1],data,&failure,&error)==0);
    assert(send(fds[0],too_big,sizeof too_big,0)==sizeof too_big);
    assert(receive_packet(fds[1],data,&failure,&error)==-1 && eq(failure,"malformed-response"));
    close(fds[0]);
    assert(receive_packet(fds[1],data,&failure,&error)==-1 && eq(failure,"peer-eof"));
    close(fds[1]);
    puts("PASS: live SEQPACKET pair credentials, message boundaries, oversize and disconnect");
}

static int child_status(pid_t child)
{
    int status;
    assert(waitpid(child,&status,0)==child && WIFEXITED(status));
    return WEXITSTATUS(status);
}

static void forked_listener(void)
{
    int ready[2], drain[2];
    assert(pipe2(ready,O_CLOEXEC|O_NONBLOCK)==0 && pipe(drain)==0);
    uint64_t deadline=monotonic_ns()+UINT64_C(2000000000);
    char directory[]="/tmp/brick-test-forked-owner.XXXXXX";
    assert(mkdtemp(directory));
    int dir=open(directory,O_RDONLY|O_DIRECTORY|O_CLOEXEC);
    assert(dir>=0);
    struct state record={.gen=7,.good='A',.trial='B',.phase="attempted",.result="pending",
        .id="fixture",.expected={.version="v2",.payload=HEX,.image=HEX}};
    assert(store(dir,&record)==STORE_DURABLE);
    struct health_challenge challenge={0};
    uint64_t now=monotonic_ns();
    assert(health_begin(&challenge,&record,BOOT,HEX,now,now,1));
    pid_t child=fork();
    assert(child>=0);
    if(!child) {
        close(ready[0]); close(drain[1]);
        int listener=announce_trial_listener(ready[1]);
        if(listener<0) _exit(errno==EPERM || errno==EACCES ? 77 : 1);
        char gate, message[HEALTH_PACKET];
        assert(read(drain[0],&gate,1)==1);
        int connection=accept4(listener,NULL,NULL,SOCK_NONBLOCK|SOCK_CLOEXEC);
        assert(connection>=0);
        // The client has already queued both packets and closed its end.
        struct ucred reported;
        uint64_t start;
        const char *failure=NULL;
        int error=0;
        int length=receive_packet(connection,message,&failure,&error);
        assert(length>0 && peer_packet(message,(size_t)length,HEX,&reported,&start));
        length=receive_packet(connection,message,&failure,&error);
        assert(length>0 && flock(dir,LOCK_EX)==0);
        assert(load(dir,&record)==1);
        assert(publish_health(dir,&record,&challenge,message,(size_t)length,&failure)==STORE_DURABLE);
        assert(receive_packet(connection,message,&failure,&error)==-1);
        close(dir);
        close(connection); close(listener); close(drain[0]);
        _exit(0);
    }
    close(ready[1]); close(drain[0]);
    if(!await_trial_listener(ready[0],deadline)) {
        close(ready[0]); close(drain[1]);
        assert(child_status(child)==77);
        assert(unlinkat(dir,RECORD,0)==0 && close(dir)==0 && rmdir(directory)==0);
        puts("SKIP: sandbox denied abstract listener");
        return;
    }
    close(ready[0]);

    // An actual listen setup collision must not announce readiness.
    assert(pipe2(ready,O_CLOEXEC|O_NONBLOCK)==0);
    pid_t duplicate=fork();
    assert(duplicate>=0);
    if(!duplicate) {
        close(ready[0]);
        int listener=announce_trial_listener(ready[1]);
        _exit(listener<0 && errno==EADDRINUSE ? 0 : 1);
    }
    close(ready[1]);
    assert(!await_trial_listener(ready[0],monotonic_ns()+UINT64_C(2000000000)));
    close(ready[0]);
    assert(child_status(duplicate)==0);

    struct sockaddr_un address={.sun_family=AF_UNIX,.sun_path="\0" TRIAL_ENDPOINT};
    int client=socket(AF_UNIX,SOCK_SEQPACKET|SOCK_CLOEXEC,0);
    assert(client>=0);
    assert(connect(client,(struct sockaddr *)&address,
                   offsetof(struct sockaddr_un,sun_path)+sizeof TRIAL_ENDPOINT)==0);
    struct ucred peer;
    socklen_t width=sizeof peer;
    assert(getsockopt(client,SOL_SOCKET,SO_PEERCRED,&peer,&width)==0);
    assert(width==sizeof peer && peer.pid==child && peer.uid==geteuid() && peer.gid==getegid());
    char packet[HEALTH_PACKET];
    int length=snprintf(packet,sizeof packet,"BBPE1\t%s\t42\t0\t0\t10\n",HEX);
    assert(send_packet(client,packet,length));
    length=health_frame(&challenge,1,packet,sizeof packet);
    assert(send_packet(client,packet,length));
    close(client);
    assert(write(drain[1],"G",1)==1);
    close(drain[1]);
    assert(child_status(child)==0);
    assert(load(dir,&record)==1 && record.good=='B' && eq(record.result,"success"));
    assert(unlinkat(dir,RECORD,0)==0 && close(dir)==0 && rmdir(directory)==0);
    puts("PASS: forked listener owner, setup collision and confirmation after client close");
}

static void setup_pipe(void)
{
    int ready[2];
    assert(pipe2(ready,O_CLOEXEC|O_NONBLOCK)==0);
    assert(!await_trial_listener(ready[0],monotonic_ns()+10000000));
    assert(write(ready[1],"R",1)==1);
    close(ready[1]);
    assert(await_trial_listener(ready[0],monotonic_ns()+UINT64_C(1000000000)));
    assert(!await_trial_listener(ready[0],monotonic_ns()+UINT64_C(1000000000)));
    close(ready[0]);
}

static void commit(void)
{
    char directory[]="/tmp/brick-test-trial-owner.XXXXXX", packet[256];
    assert(mkdtemp(directory));
    int dir=open(directory,O_RDONLY|O_DIRECTORY|O_CLOEXEC);
    assert(dir>=0 && flock(dir,LOCK_EX)==0);
    struct state state={.gen=7,.good='A',.trial='B',.phase="attempted",.result="pending",
        .id="fixture",.expected={.version="v2",.payload=HEX,.image=HEX}}, current;
    struct health_challenge c={0};
    const char *failure=NULL;
    uint64_t now=monotonic_ns();
    assert(store(dir,&state)==STORE_DURABLE && load(dir,&current)==1);
    assert(health_begin(&c,&state,BOOT,HEX,now,now,1));
    struct trial_diagnostic diag={.boot=BOOT,.milestone="challenge-sent",
                                  .event="nonce-failure",.terminal="deadline-expired",
                                  .at=99,.last_feed=78,.detail=EAGAIN,.poll_flags=POLLIN};
    char diagnostic[DIAG_LIMIT];
    int size=diag_encode(diagnostic,&diag,&state);
    assert(size>0 && strstr(diagnostic,"BBDIAG1\t" BOOT "\t000000007\tB\tfixture\t")==diagnostic);
    assert(!strstr(diagnostic,HEX));
    assert(diag_store(dir,diagnostic,(size_t)size));
    char saved[DIAG_LIMIT];
    assert(read_text(dir,DIAGNOSTIC,saved,sizeof saved) && eq(diagnostic,saved));
    /* A directory at the temporary name forces diagnostic publication to fail
     * even under root, without changing the permissions of trial-state. */
    assert(mkdirat(dir,DIAG_TEMP,0700)==0);
    assert(!diag_store(dir,diagnostic,(size_t)size));
    assert(read_text(dir,DIAGNOSTIC,saved,sizeof saved) && eq(diagnostic,saved));
    assert(load(dir,&current)==1 && current.gen==7 && eq(current.phase,"attempted"));
    int len=health_frame(&c,1,packet,sizeof packet);
    assert(len>0);
    current.expected.version[1]='3';
    assert(publish_health(dir,&current,&c,packet,(size_t)len,&failure)==STORE_NOT_PUBLISHED && !c.used);
    assert(load(dir,&current)==1);
    assert(publish_health(dir,&current,&c,packet,(size_t)len,&failure)==STORE_DURABLE);
    assert(load(dir,&current)==1 && current.good=='B' && current.gen==8 && eq(current.result,"success"));
    assert(publish_health(dir,&current,&c,packet,(size_t)len,&failure)==STORE_NOT_PUBLISHED);
    assert(store(dir,&state)==STORE_DURABLE);
    assert(!diag_store(dir,diagnostic,(size_t)size));
    assert(load(dir,&current)==1 && transition(&current,"recover",0,"")==0);
    assert(store_at_boot(dir,&current)==STORE_DURABLE);
    assert(load(dir,&current)==1 && current.good=='A' && current.gen==8 &&
           eq(current.result,"incomplete"));
    assert(read_text(dir,DIAGNOSTIC,saved,sizeof saved) && eq(diagnostic,saved));
    assert(unlinkat(dir,DIAG_TEMP,AT_REMOVEDIR)==0 && unlinkat(dir,DIAGNOSTIC,0)==0);
    assert(unlinkat(dir,RECORD,0)==0 && close(dir)==0 && rmdir(directory)==0);
    puts("PASS: diagnostic write failure preserves prior evidence, confirmation and recovery");
}

int main(void)
{
    alarm(10);
    mounts();
    evidence();
    setup_pipe();
    local_packets();
    forked_listener();
    commit();
    struct state legacy={.gen=2,.good='A',.trial='B',.phase="ready",.result="pending",.id="old"};
    assert(transition(&legacy,"recover",0,"")==0 && legacy.good=='A' &&
        legacy.gen==3 && eq(legacy.result,"incomplete"));
    puts("PASS: mount parsing, peer evidence and simulated automatic publication");
}
