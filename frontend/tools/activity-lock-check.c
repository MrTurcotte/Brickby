/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "../src/activity_lock.h"
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static al_input sequence(void)
{
    al_input a;
    al_input_reset(&a);
    assert(!al_input_feed(&a,1u<<AL_A)); /* held on entry */
    assert(!al_input_feed(&a,0));
    assert(al_input_feed(&a,1u<<AL_A));
    assert(!al_input_feed(&a,1u<<AL_A));
    assert(!al_input_feed(&a,1u<<AL_B)); /* rolled without release */
    assert(!al_input_feed(&a,0));
    assert(al_input_feed(&a,1u<<AL_A)); /* repeated after release */
    assert(!al_input_feed(&a,0));
    assert(!al_input_feed(&a,(1u<<AL_X)|(1u<<AL_Y)));
    assert(!al_input_feed(&a,1u<<AL_Y));
    assert(!al_input_feed(&a,0));
    assert(!al_input_feed(&a,1u<<25)); /* unsupported */
    assert(!al_input_feed(&a,0));
    assert(al_input_feed(&a,1u<<AL_LEFT));
    assert(!al_sequence_valid(&a));
    assert(!al_input_feed(&a,0));
    assert(al_input_feed(&a,1u<<AL_R1));
    assert(al_sequence_valid(&a));
    assert(a.len==4 && a.keys[0]==AL_A && a.keys[1]==AL_A && a.keys[2]==AL_LEFT && a.keys[3]==AL_R1);
    return a;
}
int main(void)
{
    al_input a=sequence(), b=a;
    al_record r, readback;
    char dir[]="/tmp/brickby-activity-test-XXXXXX", path[256];
    assert(mkdtemp(dir));
    snprintf(path,sizeof path,"%s/activity.lock",dir);
    assert(al_read(path,&readback)==AL_ABSENT);
    b.keys[3]=AL_L1;
    assert(!al_create(&r,AL_GAME,"GB","Kirby.gb",true,true,&a,&b));
    assert(!al_create(&r,AL_GAME,"","Kirby.gb",true,true,&a,&a));
    assert(!al_create(&r,AL_GAME,"GB","bad\nfile",true,true,&a,&a));
    assert(al_create(&r,AL_GAME,"GB","Kirby's Dream Land.gb",true,false,&a,&a));
    assert(al_matches(&r,&a) && !al_matches(&r,&b));
    assert(al_write(path,&r));
    assert(al_read(path,&readback)==AL_VALID);
    assert(readback.kind==AL_GAME && readback.ssh_runtime && !readback.ssh_boot);
    assert(!strcmp(readback.tag,"GB") && !strcmp(readback.target,"Kirby's Dream Land.gb"));
    assert(al_matches(&readback,&a) && !al_matches(&readback,&b));
    assert(!readback.background_track[0] && !readback.background_ms);
    /* A complete v1 record predates both music extensions. */
    FILE *legacy=fopen(path,"r"); assert(legacy);
    char lines[7][AL_TARGET_MAX+1];
    for (int i=0;i<7;i++) assert(fgets(lines[i],sizeof lines[i],legacy));
    assert(!fclose(legacy));
    legacy=fopen(path,"w"); assert(legacy);
    assert(fputs("BRICKBY-ACTIVITY-1\n",legacy)>=0);
    for (int i=1;i<7;i++) assert(fputs(lines[i],legacy)>=0);
    assert(!fclose(legacy));
    assert(al_read(path,&readback)==AL_VALID && al_matches(&readback,&a));
    assert(!readback.background_track[0] && !readback.background_ms);
    assert(al_game_background(&r,"Music/Album/track.mp3",123456));
    assert(!al_game_background(&r,"bad\ntrack",0));
    assert(!al_game_background(&r,"",1));
    assert(!al_game_background(&r,"valid",UINT64_MAX));
    assert(al_write(path,&r) && al_read(path,&readback)==AL_VALID);
    assert(readback.kind==AL_GAME && readback.ssh_runtime && !readback.ssh_boot);
    assert(!strcmp(readback.tag,"GB") && !strcmp(readback.target,"Kirby's Dream Land.gb"));
    assert(!strcmp(readback.background_track,"Music/Album/track.mp3") && readback.background_ms==123456);
    assert(al_matches(&readback,&a) && !al_matches(&readback,&b));
    FILE *bad=fopen(path,"a"); assert(bad); assert(fputs("extra\n",bad)>=0); assert(!fclose(bad));
    assert(al_read(path,&readback)==AL_INVALID);
    assert(al_game_background(&r,"Music/Album/next.mp3",987));
    assert(al_write(path,&r) && al_read(path,&readback)==AL_VALID);
    assert(!strcmp(readback.background_track,"Music/Album/next.mp3") && readback.background_ms==987);
    assert(al_game_background(&r,"",0));
    assert(al_write(path,&r) && al_read(path,&readback)==AL_VALID);
    assert(!readback.background_track[0] && !readback.background_ms && al_matches(&readback,&a));
    assert(al_create(&r,AL_MUSE,"","queue-identity",false,true,&a,&a));
    assert(al_write(path,&r) && al_read(path,&readback)==AL_VALID);
    assert(readback.kind==AL_MUSE && !readback.ssh_runtime && readback.ssh_boot);
    assert(al_matches(&readback,&a));
    assert(!al_game_background(&r,"Music/Album/track.mp3",123456));
    assert(al_muse_position(&r,"Music/Album/track.mp3",123456,true));
    assert(!al_muse_position(&r,"bad\ntrack",0,false));
    assert(!al_muse_position(&r,"valid",UINT64_MAX,false));
    assert(al_write(path,&r) && al_read(path,&readback)==AL_VALID);
    assert(readback.muse_ms==123456 && readback.muse_wait && al_matches(&readback,&a));
    assert(!strcmp(readback.target,"Music/Album/track.mp3"));
    FILE *f=fopen(path,"a"); assert(f); fputs("extra\n",f); assert(!fclose(f));
    assert(al_read(path,&readback)==AL_INVALID);
    assert(al_write(path,&r));
    f=fopen(path,"w"); assert(f); fputs("BRICKBY-ACTIVITY-1\ngame\n11\nGB\n",f); assert(!fclose(f));
    assert(al_read(path,&readback)==AL_INVALID);
    assert(al_clear(path) && al_clear(path) && al_read(path,&readback)==AL_ABSENT);
    assert(!al_write("/nonexistent/brickby/activity.lock",&r));
    for (size_t i=a.len;i<AL_MAX;i++) { al_input_feed(&a,0); assert(al_input_feed(&a,1u<<AL_A)); }
    assert(al_sequence_valid(&a) && a.len==AL_MAX);
    assert(al_create(&r,AL_GAME,"GB","long.gb",false,false,&a,&a) && al_matches(&r,&a));
    al_input_feed(&a,0); assert(!al_input_feed(&a,1u<<AL_A));
    assert(a.len==AL_MAX && !al_sequence_valid(&a) && !al_matches(&r,&a));
    a.len=AL_MAX+1; assert(!al_sequence_valid(&a) && !al_matches(&r,&a));
    assert(!rmdir(dir));
    puts("activity lock foundation: all passed");
    return 0;
}
