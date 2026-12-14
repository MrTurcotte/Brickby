/* Exercise actual env.c input callbacks with synthetic physical inputs. */
#include <assert.h>
#include "../src/env.c"
static uint32_t raw;
static char emitted[600];
uint32_t diatom_port_input_state(void) { return raw; }
void diatom_port_input_poll(void) {}
void diatom_port_log(diatom_log_level lvl,const char *msg) { (void)lvl;(void)msg; }
void diatom_proto_send(const char *fmt,...) {
    va_list ap; va_start(ap,fmt); vsnprintf(emitted,sizeof emitted,fmt,ap); va_end(ap);
}
static int pressed(unsigned id) { return cb_input_state(0,RETRO_DEVICE_JOYPAD,0,id); }
static void frame(uint32_t mask) { raw=mask; cb_input_poll(); }
int main(void) {
    unsigned h,r;
    assert(turbo_parse("3",&h,&r)&&h==3&&r==3);
    assert(turbo_parse("1/600",&h,&r)&&h==1&&r==600);
    assert(!turbo_parse("0/3",&h,&r)&&!turbo_parse("1/601",&h,&r));
    assert(!turbo_parse("3/",&h,&r)&&!turbo_parse("3/1/2",&h,&r));
    assert(!turbo_parse("999999999999999",&h,&r));
    assert(diatom_input_set_map("x:a~1/600,y:b~600/1"));
    diatom_input_emit_map(); assert(!strcmp(emitted,"MAP\tmap=x:a~1/600,y:b~600/1"));
    for(unsigned f=0;f<1203;f++) {
        frame(DIATOM_BIT(DIATOM_BTN_X)|DIATOM_BIT(DIATOM_BTN_Y));
        assert(pressed(RETRO_DEVICE_ID_JOYPAD_A)==(f%601==0));
        assert(pressed(RETRO_DEVICE_ID_JOYPAD_B)==(f%601<600));
        assert(pressed(RETRO_DEVICE_ID_JOYPAD_A)==(f%601==0));
    }
    frame(0); frame(DIATOM_BIT(DIATOM_BTN_X)); assert(pressed(RETRO_DEVICE_ID_JOYPAD_A));
    assert(!diatom_input_set_map("x:b~3,y:a~601"));
    diatom_input_emit_map(); assert(!strcmp(emitted,"MAP\tmap=x:a~1/600,y:b~600/1"));
    assert(diatom_input_set_map("x:a~3"));
    for(unsigned f=0;f<12;f++) { frame(DIATOM_BIT(DIATOM_BTN_X)); assert(pressed(RETRO_DEVICE_ID_JOYPAD_A)==(f%6<3)); }
    for(unsigned f=0;f<12;f++) { frame(DIATOM_BIT(DIATOM_BTN_X)|DIATOM_BIT(DIATOM_BTN_A)); assert(pressed(RETRO_DEVICE_ID_JOYPAD_A)); }
    diatom_input_reset_map(); frame(DIATOM_BIT(DIATOM_BTN_X)); assert(!pressed(RETRO_DEVICE_ID_JOYPAD_A));
    assert(pressed(RETRO_DEVICE_ID_JOYPAD_X));
    puts("advanced turbo: actual frame timing, parser, re-anchor, OR, reset passed");
    return 0;
}
