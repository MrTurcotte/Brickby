/* SPDX-License-Identifier: GPL-3.0-or-later */
/* ChaOS: Button Mapping's tables - src/remap.c - without a device. */
#include <stdio.h>
#include <string.h>
#include "../src/remap.h"

static int fails;
static void ck(int c, const char *w) { if (!c) { printf("  FAIL %s\n", w); fails++; } }

static const char *lab(const char *tag, const rm_map *m, int b)
{
	static char buf[8][24];
	static int i;
	i = (i + 1) % 8;
	return rm_choice_label(tag, m->choice[b], buf[i], sizeof buf[i]);
}

int main(void)
{
	rm_map m;
	char spec[512];

	printf("each console's buttons, by its core's names:\n");
	rm_from_spec("MD", NULL, &m);
	ck(!strcmp(lab("MD", &m, 0), "C") && !strcmp(lab("MD", &m, 1), "B") &&
	   !strcmp(lab("MD", &m, 3), "A") && !strcmp(lab("MD", &m, 2), "Y") &&
	   !strcmp(lab("MD", &m, 4), "X") && !strcmp(lab("MD", &m, 5), "Z") &&
	   !strcmp(lab("MD", &m, 8), "Mode"), "a Genesis as Genesis Plus GX names it");
	rm_from_spec("PCE", NULL, &m);
	ck(!strcmp(lab("PCE", &m, 0), "I") && !strcmp(lab("PCE", &m, 9), "Run"), "a PC Engine's I and Run");
	rm_from_spec("GB", "x:a~3,y:b~3", &m);
	ck(!strcmp(lab("GB", &m, 2), "Turbo A") && !strcmp(lab("GB", &m, 3), "Turbo B"),
	   "the Game Boy's shipped turbo reads as Turbo A and B");
	ck(!strcmp(lab("GB", &m, 4), "None"), "and a button it has none for, None");
	rm_from_spec("GBA", NULL, &m);
	ck(!strcmp(lab("GBA", &m, 6), "Turbo L") && !strcmp(lab("GBA", &m, 4), "L"),
	   "GBA keeps mGBA's own turbo L on L2");

	printf("into a SETMAP line and back:\n");
	rm_from_spec("SFC", "a:b,b:a,x:y~3,start:select,select:none", &m);
	ck(rm_to_spec("SFC", &m, spec, sizeof spec), "it fits");
	ck(!strcmp(spec, "a:b,b:a,x:y~3,y:y,l1:l1,r1:r1,l2:none,r2:none,select:none,start:select"),
	   "every button, whole, turbo with its period");
	{
		rm_map back;
		rm_from_spec("SFC", spec, &back);
		ck(!memcmp(&back, &m, sizeof m), "and read back the same");
	}
	ck(!strstr(spec, "menu"), "MENU is never in it");

/* Independent turbo periods must survive saving and loading. */
rm_from_spec("GBA", "x:a~7,y:b~20", &m);

ck(m.period[2] == 7, "X turbo period loaded");
ck(m.period[3] == 20, "Y turbo period loaded");

ck(rm_to_spec("GBA", &m, spec, sizeof spec),
   "custom turbo map fits");

ck(strstr(spec, "x:a~7/7/1/2") != NULL,
   "X turbo period saved");

ck(strstr(spec, "y:b~20/20/1/2") != NULL,
   "Y turbo period saved");

{
    rm_map back;
    rm_from_spec("GBA", spec, &back);

    ck(!memcmp(&back, &m, sizeof m),
       "custom periods survive round trip");
}

rm_from_spec("GBA", "x:a~0,y:b~601", &m);

ck(m.period[2] == RM_TURBO,
   "invalid low period uses default");

ck(m.period[3] == RM_TURBO,
   "invalid high period uses default");

    printf("advanced timing, linked/unlinked, dormant settings and wire:\n");
    rm_from_spec("GBA", "x:a~7,y:b~20", &m);
    ck(m.mode[2]==RM_CUSTOM && m.linked[2] && m.released[2]==7, "legacy migrated to linked custom");
    rm_set_link(&m,2,false);
    rm_adjust(&m,2,true,593);
    ck(m.period[2]==7 && m.released[2]==600 && m.period[3]==20, "unlinked max and independent source");
    ck(rm_to_wire("GBA",&m,spec,sizeof spec) && strstr(spec,"x:a~7/600"), "asymmetric wire");
    rm_set_mode("GBA",&m,2,RM_DEFAULT);
    ck(rm_to_wire("GBA",&m,spec,sizeof spec) && strstr(spec,"x:a~3,"), "default overrides custom");
    rm_set_mode("GBA",&m,2,RM_OFF);
    ck(rm_to_wire("GBA",&m,spec,sizeof spec) && strstr(spec,"x:a,"), "off sends ordinary binding");
    ck(rm_to_spec("GBA",&m,spec,sizeof spec) && strstr(spec,"x:a~7/600/0/0"), "off retains custom settings");
    { rm_map back; rm_from_spec("GBA",spec,&back);
      ck(!memcmp(&back,&m,sizeof m), "dormant custom roundtrip"); m=back; }
    rm_set_mode("GBA",&m,2,RM_CUSTOM);
    ck(rm_to_wire("GBA",&m,spec,sizeof spec) && strstr(spec,"x:a~7/600"), "restored custom");
    rm_set_link(&m,2,true);
    ck(m.period[2]==7 && m.released[2]==7, "link copies held to released");
    rm_adjust(&m,2,false,-900);
    ck(m.period[2]==1 && m.released[2]==1, "linked minimum");
    rm_adjust(&m,2,true,900);
    ck(m.period[2]==600 && m.released[2]==600, "linked maximum");
    rm_step_target("GBA",&m,2,1);
    ck(m.mode[2]==RM_CUSTOM && !strcmp(lab("GBA",&m,2),"Turbo B"), "target change retains timing");
    rm_from_spec("GBA","x:a~3/3/0/2,y:b~3/3/1/2",&m);
    ck(m.mode[2]==RM_CUSTOM && !m.linked[2] && m.mode[3]==RM_CUSTOM, "custom 3/3 distinguished from default");
    rm_from_spec("GBA","x:a~99999999999999999,y:b~1/0",&m);
    ck(m.period[2]==3 && m.mode[2]==RM_DEFAULT && m.period[3]==3, "malformed timing falls back");
    rm_from_spec("GBA","x:a~1/2/0/2",&m);
    ck(!rm_to_spec("GBA",&m,spec,4), "small output rejected");

	if (fails) { printf("%d FAILED\n", fails); return 1; }
	printf("ok: every check passed\n");
	return 0;
}
