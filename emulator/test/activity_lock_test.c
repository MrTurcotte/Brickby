/* SPDX-License-Identifier: GPL-3.0-or-later */
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>
#include "diatom.h"
#include "activity_policy.h"
void diatom_port_log(diatom_log_level l, const char *s) { (void)l; (void)s; }
static void send_line(int fd, const char *line, diatom_msg_kind expected, bool locked)
{
    diatom_msg m;
    assert(write(fd,line,strlen(line))==(ssize_t)strlen(line));
    assert(diatom_proto_poll(&m,1000,false)==expected);
    if (expected==DIATOM_MSG_RUN) assert(m.activity_lock==locked);
    else assert((m.on==1)==locked);
}
int main(void)
{
    char dir[]="/tmp/brickby-lock-proto-XXXXXX";
    struct sockaddr_un a={.sun_family=AF_UNIX}; diatom_msg m;
    assert(mkdtemp(dir)); snprintf(a.sun_path,sizeof a.sun_path,"%s/s",dir);
    assert(diatom_proto_listen(a.sun_path));
    int fd=socket(AF_UNIX,SOCK_STREAM,0); assert(fd>=0);
    assert(connect(fd,(struct sockaddr*)&a,sizeof a)==0);
    assert(diatom_proto_poll(&m,1000,false)==DIATOM_MSG_NONE);
    char hello[256]={0}; assert(read(fd,hello,sizeof hello-1)>0); assert(strstr(hello,"activity_lock=1"));
    send_line(fd,"RUN\tactivity_lock=1\n",DIATOM_MSG_RUN,true);
    send_line(fd,"RUN\n",DIATOM_MSG_RUN,false);
    send_line(fd,"SETLOCK\ton=1\n",DIATOM_MSG_SETLOCK,true);
    send_line(fd,"SETLOCK\ton=0\n",DIATOM_MSG_SETLOCK,false);
    for(int i=AL_HOTKEY_QUIT;i<=AL_HOTKEY_LOAD;i++) {
        assert(al_hotkey_allowed(false,(al_hotkey)i));
        assert(al_hotkey_allowed(true,(al_hotkey)i)==(i>=AL_HOTKEY_STATUS));
    }
    close(fd);diatom_proto_close();assert(rmdir(dir)==0);
    puts("activity lock protocol and hotkey policy: all passed");
}
