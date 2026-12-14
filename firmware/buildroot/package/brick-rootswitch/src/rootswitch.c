#define _GNU_SOURCE
/* rootswitch: the TrimUI Brick's whole initramfs.
 *
 * The boot script (board/brick/boot.cmd) loads brick/boot/initramfs.cpio.gz
 * and runs /rdinit; this is that /rdinit. It finds the card's GPT partition
 * named plastron-root, mounts it (squashfs, read-only) and hands over to its
 * /sbin/init, which runs plastron's Brick system from there. No shell and no
 * BusyBox: built static (package/brick-rootswitch), packed by
 * board/brick/post-image.sh.
 *
 * AB-08d.4 experimental integrated selector and manual confirmation.
 * Isolated state directory; no production health or update installer.
 */
#include <dirent.h>
#include <errno.h>
#include <linux/watchdog.h>
#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <stdint.h>
#include <stddef.h>
#include <sys/syscall.h>
#include <sys/wait.h>
#include <signal.h>
#include <stdlib.h>
#include <linux/fs.h>
#include <sys/ioctl.h>
#include <sys/mount.h>
#include <sys/stat.h>
#include <sys/prctl.h>
#include <sys/file.h>
#include <time.h>
#include <unistd.h>

#define ROOT_LABEL "plastron-root"
#define ROOT_B_LABEL "plastron-root-b"
#define STATE_LABEL "plastron-state"
#define AB_STATE "/ab-state"
#define AB_SLOT AB_STATE "/brickby-ab/slot"
#define GAMES_LABEL "tortos"

static void say(const char *message)
{
	int fd = open("/dev/kmsg", O_WRONLY);

	if (fd >= 0) {
		dprintf(fd, "rootswitch: %s\n", message);
		close(fd);
	}
}

/* The partition's device name, from its uevent's PARTNAME (GPT names) */
static int find_partition(const char *label, char *device, size_t size)
{
	DIR *dir = opendir("/sys/class/block");
	struct dirent *entry;
	int found = 0;

	if (!dir)
		return 0;
	while (!found && (entry = readdir(dir))) {
		char path[300], line[128];
		FILE *uevent;

		snprintf(path, sizeof path, "/sys/class/block/%s/uevent", entry->d_name);
		uevent = fopen(path, "r");
		if (!uevent)
			continue;
		while (fgets(line, sizeof line, uevent)) {
			if (strncmp(line, "PARTNAME=", 9) == 0 &&
			    strncmp(line + 9, label, strlen(label)) == 0 &&
			    strcmp(line + 9 + strlen(label), "\n") == 0) {
				snprintf(device, size, "/dev/%s", entry->d_name);
				found = 1;
				break;
			}
		}
		fclose(uevent);
	}
	closedir(dir);
	return found;
}

/* rootupdate=1 on the kernel's command line, from the boot script */
static int update_asked(void)
{
	char cmdline[1024];
	ssize_t n = -1;
	int fd;

	mkdir("/proc", 0755);
	if (mount("proc", "/proc", "proc", 0, NULL) != 0)
		return 0;
	fd = open("/proc/cmdline", O_RDONLY);
	if (fd >= 0) {
		n = read(fd, cmdline, sizeof cmdline - 1);
		close(fd);
	}
	umount("/proc");
	if (n <= 0)
		return 0;
	cmdline[n] = 0;
	return strstr(cmdline, " rootupdate=1") != NULL;
}

/* AB-07: manual selection only. Read one exact slot letter, optionally LF.
 * Missing, malformed or inaccessible selection means A. Never write state
 * from this initramfs, including ext4 journal replay. */
static int slot_b_requested(const char *path)
{
	char value[3];
	struct stat st;
	ssize_t n;
	int fd = open(path, O_RDONLY | O_NOFOLLOW | O_NONBLOCK);

	if (fd < 0)
		return 0;
	if (fstat(fd, &st) != 0 || !S_ISREG(st.st_mode)) {
		close(fd);
		return 0;
	}
	n = read(fd, value, sizeof value);
	close(fd);
	return (n == 1 && value[0] == 'B') ||
	       (n == 2 && value[0] == 'B' && value[1] == '\n');
}

#include "transaction.h"
#include "trial-health.h"

static enum store_result store_at_boot(int dir,const struct state *s)
{
    enum store_result result = store(dir,s);
    if (result == STORE_DURABILITY_UNKNOWN)
        say("trial-state renamed; directory sync failed, durability unknown");
    return result;
}

static void show(const struct state *s)
{
    printf("generation=%u\nknown_good=%c\ntrial=%c\nphase=%s\nresult=%s\nupdate_id=%s\nnotice_pending=%s\n",s->gen,s->good,s->trial,s->phase,s->result,s->id,
        (eq(s->result,"success")||eq(s->result,"incomplete"))?"yes":"no");
    if(has_identity(s)) printf("expected_version=%s\npayload_id=%s\nimage_sha256=%s\n",
                               s->expected.version,s->expected.payload,s->expected.image);
}
/* CLI deliberately exposes only init/stage/show/ack. No manual record commit.
 * Use a dedicated test directory, never the AB-07 selector or AB-08c receipts. */
static int cli(int argc,char **argv)
{
    struct state s; int dir,present,rc=1; const char *base,*cmd;
    if(argc<4) goto usage;
    base=strrchr(argv[2],'/'); base=base?base+1:argv[2];
    if(!eq(base,INTEGRATED)) goto usage;
    cmd=argv[3];
    dir=open(argv[2],O_RDONLY|O_DIRECTORY|O_NOFOLLOW|O_CLOEXEC);
    if(dir<0) {perror("open directory"); return 1;}
    if(flock(dir,LOCK_EX)<0) goto out;
    present=load(dir,&s);
    if(present<0) goto out;
    if(eq(cmd,"show") && argc==4 && present==1) {show(&s); rc=0; goto out;}
    if(eq(cmd,"init") && argc==5 && present==0 && strlen(argv[4])==1 && slot(argv[4][0])) {
        memset(&s,0,sizeof s); s.gen=1; s.good=argv[4][0]; s.trial='-'; strcpy(s.phase,"stable"); strcpy(s.result,"none"); strcpy(s.id,"-");
    } else if(present!=1) goto out;
    else if(eq(cmd,"stage") && argc==9 && strlen(argv[4])==1) {
        struct trial_identity identity={0};
        if(strlen(argv[6])>=sizeof identity.version || strlen(argv[7])!=64 || strlen(argv[8])!=64)
            goto out;
        strcpy(identity.version,argv[6]);
        strcpy(identity.payload,argv[7]);
        strcpy(identity.image,argv[8]);
        if(verified_stage(&s,argv[4][0],argv[5],&identity)<0) goto out;
    }
    else if(eq(cmd,"ack") && argc==4) {if(transition(&s,cmd,0,"")<0) goto out;}
    else goto out;
    enum store_result saved = store(dir,&s);
    if(saved == STORE_DURABILITY_UNKNOWN) {
        fprintf(stderr,"trial-state renamed; durability unknown; inspect before retrying\n");
        goto out;
    }
    if(saved != STORE_DURABLE) goto out;
    show(&s); rc=0;
out:
    close(dir);
    if(rc) fprintf(stderr,"FAIL: state operation refused or I/O failure; inspect before retrying\n");
    return rc;
usage:
    fprintf(stderr,"usage: rdinit --state DIR/ab08-integrated init A|B / stage A|B ID VERSION PAYLOAD_SHA256 SLOT_SHA256 / show / ack\n"); return 1;
}
#include "trial-owner.h"
#include "trial-diagnostic.h"

static volatile sig_atomic_t shutdown_requested;
static void supervisor_signal(int sig)
{
    if(sig==SIGTERM) shutdown_requested=1;
}

static void disarm(int fd)
{
    if(write(fd,"V",1)!=1) say("AB-08d.4: magic close failed");
    if(close(fd)!=0) say("AB-08d.4: watchdog close failed");
}

/* Called with the state lock held, after live mount and process checks. */
static enum store_result publish_health(int dir,struct state *current,
        struct health_challenge *challenge,const char *packet,size_t size,const char **failure)
{
    *failure="malformed-response";
    if(!health_accept(challenge,current,challenge->boot,monotonic_ns(),1,packet,size))
        return STORE_NOT_PUBLISHED;
    *failure=shutdown_requested ? "shutdown-signal" : "confirmation-transition";
    if(shutdown_requested || transition(current,"confirm",0,"")<0)
        return STORE_NOT_PUBLISHED;
    uint64_t now=monotonic_ns();
    if(!now || now>=challenge->deadline_ns) {
        *failure=now ? "deadline-expired" : "clock-failure";
        return STORE_NOT_PUBLISHED;
    }
    enum store_result result=store_at_boot(dir,current);
    *failure=result==STORE_DURABILITY_UNKNOWN ? "confirmation-durability-unknown" : "confirmation-publication";
    return result;
}

static enum store_result confirm_health(int procfd,int root,int front,int diatom,
    const struct ucred *client,uint64_t front_start,const struct ucred *peer,uint64_t peer_start,
    struct health_challenge *challenge,const char *packet,size_t size,const char **failure)
{
    *failure="confirmation-revalidation";
    int dir=openat(root,"var/lib/state/brickby-ab/" INTEGRATED,
                   O_RDONLY|O_DIRECTORY|O_NOFOLLOW|O_CLOEXEC);
    if(dir<0) return STORE_NOT_PUBLISHED;
    enum store_result result=STORE_NOT_PUBLISHED;
    struct state current;
    if(flock(dir,LOCK_EX|LOCK_NB)==0 && load(dir,&current)==1 &&
       validate_root(procfd,root,&challenge->attempted) &&
       process_matches(procfd,front,root,NATIVE_APP "brickby.elf",front_start,client->uid,client->gid) &&
       process_matches(procfd,diatom,root,NATIVE_APP "diatom",peer_start,peer->uid,peer->gid) &&
       same_object(root,".",procfd,"1/root"))
        result=publish_health(dir,&current,challenge,packet,size,failure);
    close(dir);
    return result;
}

static void trial_child(int wdt,int procfd,int ready,struct state expected,uint64_t armed)
{
    struct sigaction sa={.sa_handler=supervisor_signal}, ignore={.sa_handler=SIG_IGN};
    int listener=-1, connection=-1, root=-1, front=-1, diatom=-1;
    struct ucred client={0}, peer={0};
    uint64_t front_start=0, peer_start=0;
    struct health_challenge challenge={0};
    int confirmed=0, writer=-1, checkpoint=0, error=0, flags=0;
    const char *failure="none";
    struct trial_diagnostic diag={.milestone="listener-ready",.event="none",.terminal="none"};
    if(sigaction(SIGUSR1,&ignore,NULL)<0 || sigaction(SIGTERM,&sa,NULL)<0 ||
       prctl(PR_SET_NAME,"ab08-wdt-wait",0,0,0)<0 ||
       ioctl(wdt,WDIOC_KEEPALIVE,0)<0) _exit(1);
    diag.last_feed=monotonic_ns();
    listener=announce_trial_listener(ready);
    if(listener<0) _exit(1);
    int diagnostics=diag_reap_children() && read_boot_id(procfd,diag.boot);
    uint64_t next_feed=armed;
    for(;;) {
        uint64_t now=monotonic_ns();
        error=flags=0;
        if(!now) {failure="clock-failure"; error=errno; break;}
        if(!confirmed && (shutdown_requested || now>=armed+HEALTH_WINDOW_NS)) {
            failure=shutdown_requested ? "shutdown-signal" : "deadline-expired";
            break;
        }
        if(confirmed && shutdown_requested) {disarm(wdt); _exit(0);}
        if(now>=next_feed) {
            if(ioctl(wdt,WDIOC_KEEPALIVE,0)<0) {failure="watchdog-ioctl"; error=errno; break;}
            if(!confirmed) diag.last_feed=now;
            next_feed=now+UINT64_C(2000000000);
        }
        uint64_t next=next_feed;
        if(!confirmed && next>armed+HEALTH_WINDOW_NS) next=armed+HEALTH_WINDOW_NS;
        struct pollfd io={connection>=0?connection:listener,POLLIN,0};
        int available=poll(&io,1,(int)((next-now+999999)/1000000));
        if(confirmed) continue;
        if(available<0 && errno!=EINTR) diag_event(&diag,"poll-error",errno,0);
        if(available<=0) continue;
        flags=io.revents;
        if(connection<0) {
            int fd=accept4(listener,NULL,NULL,SOCK_NONBLOCK|SOCK_CLOEXEC);
            if(fd<0) {
                if(errno!=EAGAIN && errno!=EINTR) diag_event(&diag,"accept-error",errno,flags);
                continue;
            }
            const char *rejected=NULL;
            socklen_t length=sizeof client;
            if(getsockopt(fd,SOL_SOCKET,SO_PEERCRED,&client,&length)<0) {
                rejected="frontend-credentials";
                error=errno;
            } else if(length!=sizeof client || client.uid!=0 || client.gid!=0) {
                rejected="frontend-credentials";
            } else {
                root=openat(procfd,"1/root",O_RDONLY|O_DIRECTORY|O_CLOEXEC);
                front=process_fd(procfd,client.pid);
                front_start=front<0?0:start_time(front);
                char boot[37],nonce[65];
                now=monotonic_ns();
                if(root<0 || front<0 ||
                   !process_matches(procfd,front,root,NATIVE_APP "brickby.elf",front_start,client.uid,client.gid))
                    rejected="frontend-identity";
                else if(!validate_root(procfd,root,&expected))
                    rejected="frontend-root";
                else if(!boot_nonce(procfd,boot,nonce,&error))
                    rejected="nonce-failure";
                else if(!health_begin(&challenge,&expected,boot,nonce,armed,now,1))
                    rejected="challenge-rejected";
            }
            if(rejected) {
                if(root>=0) close(root);
                if(front>=0) close(front);
                root=front=-1;
                close(fd);
                diag_event(&diag,rejected,error,flags);
            } else {
                connection=fd;
                close(listener); listener=-1; /* No replacement after issuance. */
                diag.milestone="challenge-reserved";
                char msg[HEALTH_PACKET];
                int size=snprintf(msg,sizeof msg,"BBDL1\t%" PRIu64 "\n",challenge.deadline_ns);
                errno=0;
                if(!send_packet(fd,msg,size) || !send_packet(fd,msg,health_frame(&challenge,0,msg,sizeof msg))) {
                    failure="challenge-send";
                    error=errno;
                    break;
                }
                diag.milestone="challenge-sent";
                diag_event(&diag,"challenge-sent",0,flags);
            }
            if(diagnostics && !checkpoint) {
                int discard[]={wdt,listener,connection,root,front};
                writer=diag_writer(procfd,discard,sizeof discard/sizeof discard[0]);
                diag_send(writer,&diag,&expected);
                checkpoint=1;
            }
        } else {
            char packet[HEALTH_PACKET];
            int size=receive_packet(connection,packet,&failure,&error);
            if(!size) continue;
            if(size<0) break;
            if(diatom<0) {
                if(!peer_packet(packet,(size_t)size,challenge.nonce,&peer,&peer_start) ||
                   peer.uid!=client.uid || peer.gid!=client.gid) {failure="malformed-response"; break;}
                diatom=process_fd(procfd,peer.pid);
                if(diatom<0 || !process_matches(procfd,diatom,root,NATIVE_APP "diatom",
                                                peer_start,peer.uid,peer.gid)) {failure="diatom-identity"; break;}
                diag.milestone="diatom-authenticated";
                continue;
            }
            if(ioctl(wdt,WDIOC_KEEPALIVE,0)<0) {failure="watchdog-ioctl"; error=errno; break;}
            diag.last_feed=monotonic_ns();
            enum store_result result=confirm_health(procfd,root,front,diatom,&client,front_start,
                                                    &peer,peer_start,&challenge,packet,(size_t)size,&failure);
            if(result!=STORE_DURABLE) break;
            confirmed=1;
            diag.milestone="confirmation-durable";
            diag.terminal="confirmed";
            diag_event(&diag,"confirmed",0,flags);
            diag_send(writer,&diag,&expected);
            if(writer>=0) {close(writer); writer=-1;}
            close(connection); connection=-1;
            close(root); root=-1;
            close(front); front=-1;
            close(diatom); diatom=-1;
            close(procfd); procfd=-1;
            (void)prctl(PR_SET_NAME,"ab08-wdt-good",0,0,0);
            say("Brick trial health confirmed; watchdog retained");
        }
    }
    if(!confirmed && diagnostics) {
        if(!checkpoint && !shutdown_requested) {
            int discard[]={wdt,listener,connection,root,front,diatom};
            writer=diag_writer(procfd,discard,sizeof discard/sizeof discard[0]);
        }
        diag.terminal=failure;
        /* Preserve a prior rejection when it was followed by deadline expiry. */
        if(!eq(failure,"deadline-expired")) diag_event(&diag,failure,error,flags);
        else diag.at=monotonic_ns();
        diag_send(writer,&diag,&expected);
        if(writer>=0) close(writer);
    }
    if(listener>=0) close(listener);
    if(connection>=0) close(connection);
    if(root>=0) close(root);
    if(front>=0) close(front);
    if(diatom>=0) close(diatom);
    close(procfd);
    say("AB-08d.4: withholding watchdog feeding");
    for(;;) pause();
}
/* Returns selected slot and sets supervised when a trial has been armed.
 * A missing integrated record retains AB-07 manual selection. Invalid or
 * unavailable state means rescue A, not a guessed known-good slot. */
static char integrated_select(int asked,int *supervised)
{
    char state[300], chosen='A'; struct state s; int parent=-1,dir=-1,wdt=-1,procfd=-1,timeout=0,trial=0,has_mount=0;
    *supervised=0;
    if(!find_partition(STATE_LABEL,state,sizeof state) || strcmp(state,"/dev/mmcblk0p4")!=0 || mkdir(AB_STATE,0700)!=0 || mount(state,AB_STATE,"ext4",MS_NOSUID|MS_NODEV|MS_NOEXEC,NULL)!=0) goto out;
    has_mount=1;
    parent=open(AB_STATE "/brickby-ab",O_RDONLY|O_DIRECTORY|O_NOFOLLOW|O_CLOEXEC);
    if(parent<0) {if(errno==ENOENT) chosen=slot_b_requested(AB_SLOT)?'B':'A'; goto out;}
    dir=openat(parent,INTEGRATED,O_RDONLY|O_DIRECTORY|O_NOFOLLOW|O_CLOEXEC);
    if(dir<0) {if(errno==ENOENT) chosen=slot_b_requested(AB_SLOT)?'B':'A'; goto out;}
    if(flock(dir,LOCK_EX|LOCK_NB)<0) goto out;
    int present=load(dir,&s);
    if(present==0) {chosen=slot_b_requested(AB_SLOT)?'B':'A'; goto out;}
    if(present<0) {say("AB-08d.4: invalid record; rescue A"); goto out;}
    chosen=s.good;
    if(eq(s.phase,"attempted") || (eq(s.phase,"ready") && !has_identity(&s))) {
        if(transition(&s,"recover",0,"")<0 || store_at_boot(dir,&s)<0) say("AB-08d.4: recovery record write failed; known-good boot");
        else say("AB-08d.4: incomplete trial recovered");
    } else if(eq(s.phase,"ready") && !asked) {
        if(transition(&s,"attempt",0,"")<0 || store_at_boot(dir,&s)<0) {say("AB-08d.4: attempt not durable; known-good boot"); goto out;}
        /* Prepare proc BEFORE arming. If preparation fails, do not trial. */
        if(mount("proc","/proc","proc",0,NULL)!=0) goto failed;
        procfd=open("/proc",O_RDONLY|O_DIRECTORY|O_CLOEXEC);
        if(procfd<0) goto failed;
        wdt=open("/dev/watchdog",O_WRONLY|O_CLOEXEC);
        if(wdt<0 || ioctl(wdt,WDIOC_GETTIMEOUT,&timeout)!=0 || timeout!=16) goto failed;
        trial=1;
        goto out;
failed:
        if(transition(&s,"recover",0,"")<0 || store_at_boot(dir,&s)<0) say("AB-08d.4: failed setup record update failed");
        else say("AB-08d.4: trial setup failed; known-good boot");
    }
out:
    if(dir>=0) close(dir);
    if(parent>=0) close(parent);
    if(has_mount && umount(AB_STATE)!=0) {say("AB-08d.4: state unmount failed; no trial"); trial=0;}
    uint64_t armed=monotonic_ns();
    int setup[2];
    if(trial && armed && pipe2(setup,O_CLOEXEC|O_NONBLOCK)==0) {
        struct sigaction obsolete={.sa_handler=SIG_IGN}, previous;
        if(ioctl(wdt,WDIOC_KEEPALIVE,0)==0 &&
           sigaction(SIGUSR1,&obsolete,&previous)==0) {
            pid_t child=fork();
            if(child==0) {
                close(setup[0]);
                trial_child(wdt,procfd,setup[1],s,armed);
                _exit(1);
            }
            (void)sigaction(SIGUSR1,&previous,NULL);
            close(setup[1]);
            if(child>0 && await_trial_listener(setup[0],armed+UINT64_C(2000000000))) {
                close(setup[0]); close(wdt); close(procfd);
                *supervised=1; return s.trial;
            }
            if(child>0) {
                kill(child,SIGKILL);
                /* Retain the watchdog handle until the child has released its
                 * copy. If that cannot be established, let it reset this boot. */
                uint64_t deadline=armed+UINT64_C(3000000000);
                for(;;) {
                    pid_t reaped=waitpid(child,NULL,WNOHANG);
                    if(reaped==child || (reaped<0 && errno==ECHILD)) break;
                    uint64_t now=monotonic_ns();
                    if(!now || now>=deadline) {
                        say("trial supervisor setup failed; awaiting watchdog recovery");
                        for(;;) pause();
                    }
                    usleep(10000);
                }
            }
        } else close(setup[1]);
        close(setup[0]);
    }
    if(wdt>=0) disarm(wdt);
    if(procfd>=0) close(procfd);
    /* /proc is not moved; leave no mount behind for normal boot. */
    (void)umount("/proc");
    return chosen;
}
int main(int argc,char **argv)
{
	char device[300], slot_b[300];
	int i, fd, ab, asked, supervised=0;
	char selected='A';
	if(argc==2 && eq(argv[1],"--state-format")) {
        puts("BBAB2-health-v1");
        return 0;
    }
	if(argc>1 && eq(argv[1],"--state")) return cli(argc,argv);
	if(getpid()!=1) {fprintf(stderr,"Refusing boot mode outside PID 1\n"); return 1;}

	mkdir("/dev", 0755);
	mkdir("/sys", 0755);
	mkdir("/root", 0755);
	mount("devtmpfs", "/dev", "devtmpfs", 0, NULL);
	mount("sysfs", "/sys", "sysfs", 0, NULL);
	fd = open("/dev/console", O_RDWR);
	if (fd >= 0) {
		dup2(fd, 0);
		dup2(fd, 1);
		dup2(fd, 2);
		if (fd > 2)
			close(fd);
	}

	/* The card is probed alongside the rest of the boot: up to 3 s */
	for (i = 0; i < 600 && !find_partition(ROOT_LABEL, device, sizeof device); i++)
		usleep(5000);
	if (i == 600) {
		say("no partition named " ROOT_LABEL);
		for (;;)
			pause();
	}
	/* Preserve the single-root updater only for the legacy layout. The A/B
	 * layout must not allow the old updater to overwrite a root slot. */
	ab = find_partition(ROOT_B_LABEL, slot_b, sizeof slot_b);
	asked = update_asked();
	if(asked) say("legacy root update blocked");
	if(ab && strcmp(device,"/dev/mmcblk0p2")==0 && strcmp(slot_b,"/dev/mmcblk0p3")==0)
		selected=integrated_select(asked,&supervised);
	umount("/sys");
	say(selected=='B'?"AB-08d.4: selected B":"AB-08d.4: selected A");
	if(mount(selected=='B'?slot_b:device,"/root","squashfs",MS_RDONLY,NULL)!=0) {
		if(supervised) {
			say("AB-08d.4: trial mount failed; awaiting watchdog recovery");
			for(;;) pause();
		}
		if(selected=='B' && mount(device,"/root","squashfs",MS_RDONLY,NULL)==0) {
			say("AB-08d.4: B mount failed; rescue A (record unchanged)"); selected='A';
		} else {say("can't mount root partition"); for(;;) pause();}
	}
	if(ab) say(selected=='B'?"AB-08d.4: mounted B":"AB-08d.4: mounted A");

	/* /dev comes along; then the new root takes the place of this one */
	mount("/dev", "/root/dev", NULL, MS_MOVE, NULL);
	if (chdir("/root") != 0 || mount(".", "/", NULL, MS_MOVE, NULL) != 0 ||
	    chroot(".") != 0 || chdir("/") != 0) {
		say("can't switch to the root partition");
		for (;;)
			pause();
	}
	execl("/sbin/init", "init", (char *)NULL);
	say("no /sbin/init on the root partition");
	for (;;)
		pause();
}
