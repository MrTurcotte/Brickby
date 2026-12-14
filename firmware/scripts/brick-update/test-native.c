/* SPDX-License-Identifier: GPL-3.0-or-later */
#define main native_program
#include "native.c"
#undef main
#include <assert.h>

static void put(const char *path,const char *value)
{
    FILE *stream=fopen(path,"w");
    assert(stream && fputs(value,stream)>=0 && fclose(stream)==0);
}

int main(void)
{
    char dir[]="/tmp/brick-native-fixture.XXXXXX";
    char info[128], swaps[128];
    assert(mkdtemp(dir));
    snprintf(info,sizeof info,"%s/info",dir);
    snprintf(swaps,sizeof swaps,"%s/swaps",dir);
    put(info,"MemTotal: 100000 kB\nSwapTotal: 0 kB\n");
    assert(no_swap(info,swaps));
    put(swaps,"Filename\t Type Size Used Priority\n");
    assert(no_swap(info,swaps));
    put(swaps,"Filename Type Size Used Priority\n/test file 44 0 -2\n");
    assert(!no_swap(info,swaps));
    put(swaps,"invalid\n");
    assert(!no_swap(info,swaps));
    assert(unlink(swaps)==0 && symlink("/missing-proc-fixture",swaps)==0);
    assert(!no_swap(info,swaps));
    put(info,"SwapTotal: 0 kB\nSwapTotal: 0 kB\n");
    assert(!no_swap(info,swaps));
    put(info,"SwapTotal: 1 kB\n");
    assert(!no_swap(info,swaps));

    struct native system={.active='A'};
    for(unsigned p=1;p<=5;p++) {
        system.partitions[p]=makedev(179,p);
        assert(partition_unique(&system,p));
    }
    system.partitions[3]=system.partitions[2];
    assert(!partition_unique(&system,3));
    system.partitions[3]=makedev(179,3);
    const char *baseline=
        "14 1 179:2 / / ro - squashfs /dev/a ro\n"
        "15 1 179:4 / /var/lib/state rw,nosuid,nodev - ext4 /dev/state rw\n"
        "16 1 179:5 / /mnt/SDCARD rw - exfat /dev/data rw\n";
    put(info,baseline);
    assert(mounts(info,&system,3));
    assert(!mounts(info,&system,2));
    char text[1024];
    snprintf(text,sizeof text,"%s17 1 179:3 / /elsewhere ro - squashfs /dev/b ro\n",baseline);
    put(info,text);
    assert(!mounts(info,&system,3));
    snprintf(text,sizeof text,"%s17 1 0:10 / /var/lib/state rw - tmpfs tmpfs rw\n",baseline);
    put(info,text);
    assert(!mounts(info,&system,3));
    put(info,"14 1 179:2 / / rw - squashfs /dev/a rw\n");
    assert(!mounts(info,&system,3));
    assert(unlink(info)==0 && unlink(swaps)==0 && rmdir(dir)==0);
    puts("native mount and swap parser fixtures passed");
    return 0;
}
