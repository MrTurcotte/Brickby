/* SPDX-License-Identifier: GPL-3.0-or-later */
/* ChaOS: Button Mapping. See remap.h. */
#include "remap.h"

#include <stdio.h>
#include <string.h>
#include <strings.h>
#include <stdlib.h>

static const char *const BTN_ID[RM_BUTTONS] = {
	"a", "b", "x", "y", "l1", "r1", "l2", "r2", "select", "start"
};
static const char *const BTN_LABEL[RM_BUTTONS] = {
	"A", "B", "X", "Y", "L1", "R1", "L2", "R2", "Select", "Start"
};

const char *rm_button_id(int i)    { return i >= 0 && i < RM_BUTTONS ? BTN_ID[i] : ""; }
const char *rm_button_label(int i) { return i >= 0 && i < RM_BUTTONS ? BTN_LABEL[i] : ""; }

/* Each console's pad, as its core names the retropad's buttons (their input
 * descriptors), in the order a player reads them */
typedef struct { const char *target, *label; } pad_btn;
typedef struct { const char *tags; pad_btn btn[RM_BUTTONS]; } pad;

static const pad PADS[] = {
	/* FCEUmm, mGBA */
	{ "NES GB GBC", { { "a", "A" }, { "b", "B" }, { "select", "Select" },
	                  { "start", "Start" } } },
	/* mGBA's own turbo L and R are on the retropad's L2 and R2 */
	{ "GBA", { { "a", "A" }, { "b", "B" }, { "l1", "L" }, { "r1", "R" },
	           { "select", "Select" }, { "start", "Start" },
	           { "l2", "Turbo L" }, { "r2", "Turbo R" } } },
	/* Snes9x 2010 */
	{ "SFC", { { "a", "A" }, { "b", "B" }, { "x", "X" }, { "y", "Y" },
	           { "l1", "L" }, { "r1", "R" }, { "select", "Select" },
	           { "start", "Start" } } },
	/* Genesis Plus GX: its six-button pad on the retropad (libretro.c's
	 * descriptors: Y is A, B is B, A is C, L is X, X is Y, R is Z) */
	{ "MD", { { "y", "A" }, { "b", "B" }, { "a", "C" }, { "l1", "X" },
	          { "x", "Y" }, { "r1", "Z" }, { "select", "Mode" },
	          { "start", "Start" } } },
	/* Genesis Plus GX's Master System and Game Gear: Button 1 and 2 */
	{ "SMS", { { "b", "1" }, { "a", "2" }, { "start", "Pause" } } },
	{ "GG", { { "b", "1" }, { "a", "2" }, { "start", "Start" } } },
	/* Beetle PCE Fast */
	{ "PCE", { { "a", "I" }, { "b", "II" }, { "select", "Select" },
	           { "start", "Run" } } },
	/* ChaOS: PCSX-ReARMed, the PlayStation pad (its input descriptors: B is
	 * Cross, A Circle, Y Square, X Triangle) */
	{ "PS", { { "b", "Cross" }, { "a", "Circle" }, { "y", "Square" }, { "x", "Triangle" },
	          { "l1", "L1" }, { "r1", "R1" }, { "l2", "L2" }, { "r2", "R2" },
	          { "select", "Select" }, { "start", "Start" } } },
	/* Beetle NeoPop */
	{ "NGP NGPC", { { "a", "A" }, { "b", "B" }, { "start", "Option" } } },
};

static const pad *pad_of(const char *tag)
{
	size_t i;
	char want[16];

	snprintf(want, sizeof want, " %s ", tag ? tag : "");
	for (i = 0; i < sizeof PADS / sizeof PADS[0]; i++) {
		char tags[64];
		snprintf(tags, sizeof tags, " %s ", PADS[i].tags);
		if (strstr(tags, want)) return &PADS[i];
	}
	return &PADS[2];       /* the SNES pad: every face button and shoulder */
}

int rm_choices(const char *tag, rm_choice *out)
{
	const pad *p = pad_of(tag);
	int n = 0, i;

	for (i = 0; i < RM_BUTTONS && p->btn[i].target; i++)
		out[n++] = (rm_choice){ p->btn[i].target, p->btn[i].label, false };
	for (i = 0; i < RM_BUTTONS && p->btn[i].target; i++)
		if (strcmp(p->btn[i].target, "select") && strcmp(p->btn[i].target, "start") &&
		    strncmp(p->btn[i].label, "Turbo", 5))
			out[n++] = (rm_choice){ p->btn[i].target, p->btn[i].label, true };
	out[n++] = (rm_choice){ "none", "None", false };
	return n;
}

static int choice_of(const rm_choice *c, int n, const char *target, bool turbo)
{
	int i;
	for (i = 0; i < n; i++)
		if (!strcmp(c[i].target, target) && c[i].turbo == turbo) return i;
	return n - 1;          /* None */
}

static int valid(int n) { return n >= RM_TURBO_MIN && n <= RM_TURBO_MAX; }

bool rm_can_turbo(const char *tag, const rm_map *m, int b)
{
    rm_choice c[RM_CHOICES];
    int n = rm_choices(tag, c), k = m->choice[b];
    return k >= 0 && k < n && choice_of(c, n, c[k].target, true) != n - 1;
}

void rm_set_mode(const char *tag, rm_map *m, int b, int mode)
{
    rm_choice c[RM_CHOICES];
    int n = rm_choices(tag, c), k = m->choice[b];
    if (k < 0 || k >= n) k = n - 1;
    if (mode < RM_OFF || mode > RM_CUSTOM || !rm_can_turbo(tag, m, b)) mode = RM_OFF;
    m->mode[b] = mode;
    m->choice[b] = choice_of(c, n, c[k].target, mode != RM_OFF);
}

void rm_step_target(const char *tag, rm_map *m, int b, int dir)
{
    rm_choice c[RM_CHOICES];
    int n = rm_choices(tag, c), k = m->choice[b], mode = m->mode[b];
    if (k < 0 || k >= n) k = n - 1;
    k = choice_of(c, n, c[k].target, false);
    do { k = (k + dir + n) % n; } while (c[k].turbo);
    m->choice[b] = k;
    rm_set_mode(tag, m, b, mode);
}

void rm_set_link(rm_map *m, int b, bool linked)
{
    m->linked[b] = linked;
    if (linked) m->released[b] = m->period[b];
}

void rm_adjust(rm_map *m, int b, bool release, int delta)
{
    int *v = release ? &m->released[b] : &m->period[b];
    int next = *v + delta;
    if (next < RM_TURBO_MIN) next = RM_TURBO_MIN;
    if (next > RM_TURBO_MAX) next = RM_TURBO_MAX;
    *v = next;
    if (m->linked[b]) m->period[b] = m->released[b] = next;
}

/* Old ~N means N/N; new saved form ~H/R/L/M retains dormant settings.
 * Wire ~H/R is also readable. Invalid suffixes use the old 3/3 fallback. */
static void read_timing(const char *s, int *h, int *r, int *l, int *m)
{
    int v[4], n=0;
    *h = *r = RM_TURBO; *l = 1; *m = RM_DEFAULT;
    while (n<4) {
        int value=0;
        if (*s<'0' || *s>'9') return;
        do {
            value=value*10+(*s++-'0');
            if (value>RM_TURBO_MAX) return;
        } while (*s>='0' && *s<='9');
        v[n++]=value;
        if (!*s) break;
        if (*s++!='/') return;
        if (!*s || n==4) return;
    }
    if (n==4 && valid(v[0]) && valid(v[1]) && v[2]<=1 &&
        (!v[2] || v[0]==v[1]) && v[3]<=RM_CUSTOM) {
        *h=v[0]; *r=v[1]; *l=v[2]; *m=v[3];
    } else if (n==2 && valid(v[0]) && valid(v[1])) {
        *h=v[0]; *r=v[1]; *l=(v[0]==v[1]); *m=RM_CUSTOM;
    } else if (n==1 && valid(v[0])) {
        *h=*r=v[0]; *m=v[0]==RM_TURBO ? RM_DEFAULT : RM_CUSTOM;
    }
}

void rm_from_spec(const char *tag, const char *spec, rm_map *m)
{
    rm_choice c[RM_CHOICES];
    int n = rm_choices(tag,c), i;
    char buf[512], *save=NULL, *pair;
    memset(m,0,sizeof *m);
    for (i=0;i<RM_BUTTONS;i++) {
        m->choice[i]=choice_of(c,n,BTN_ID[i],false);
        m->period[i]=m->released[i]=RM_TURBO; m->linked[i]=1;
    }
    if (!spec || !*spec || !strcmp(spec,"identity")) return;
    snprintf(buf,sizeof buf,"%s",spec);
    for (pair=strtok_r(buf,",",&save);pair;pair=strtok_r(NULL,",",&save)) {
        char *colon=strchr(pair,':'), *tilde;
        int h=RM_TURBO,r=RM_TURBO,l=1,mode=RM_OFF;
        if (!colon) continue;
        *colon='\0'; tilde=strchr(colon+1,'~');
        if (tilde) { *tilde='\0'; read_timing(tilde+1,&h,&r,&l,&mode); }
        for(i=0;i<RM_BUTTONS;i++) if(!strcmp(pair,BTN_ID[i])) {
            m->choice[i]=choice_of(c,n,colon+1,false);
            m->period[i]=h; m->released[i]=r; m->linked[i]=l;
            rm_set_mode(tag,m,i,mode);
        }
    }
}

static bool write_map(const char *tag, const rm_map *m, char *out, int outn, bool wire)
{
    rm_choice c[RM_CHOICES];
    int n=rm_choices(tag,c), i, at=0;
    if(outn<=0) return false;
    out[0]='\0';
    for(i=0;i<RM_BUTTONS;i++) {
        int k=m->choice[i]>=0 && m->choice[i]<n ? m->choice[i] : n-1;
        int h=m->period[i], r=m->released[i], l=m->linked[i], mode=m->mode[i], w;
        char suffix[48]="";
        if (!valid(h) || !valid(r)) { h=r=RM_TURBO; l=1; }
        if (l) r=h;
        if (!c[k].turbo) mode=RM_OFF;
        if (wire) {
            if (mode==RM_DEFAULT) snprintf(suffix,sizeof suffix,"~%d",RM_TURBO);
            else if (mode==RM_CUSTOM) {
                if(h==r) snprintf(suffix,sizeof suffix,"~%d",h);
                else snprintf(suffix,sizeof suffix,"~%d/%d",h,r);
            }
        } else if (mode==RM_CUSTOM || h!=RM_TURBO || r!=RM_TURBO || !l) {
            snprintf(suffix,sizeof suffix,"~%d/%d/%d/%d",h,r,!!l,mode);
        } else if(mode==RM_DEFAULT) snprintf(suffix,sizeof suffix,"~%d",RM_TURBO);
        w=snprintf(out+at,outn-at,"%s%s:%s%s",at?",":"",BTN_ID[i],c[k].target,suffix);
        if(w<0 || w>=outn-at) return false;
        at+=w;
    }
    return true;
}

bool rm_to_spec(const char *tag,const rm_map *m,char *out,int outn)
{ return write_map(tag,m,out,outn,false); }
bool rm_to_wire(const char *tag,const rm_map *m,char *out,int outn)
{ return write_map(tag,m,out,outn,true); }

const char *rm_choice_label(const char *tag, int choice, char *buf, int n)
{
	rm_choice c[RM_CHOICES];
	int k = rm_choices(tag, c);

	if (choice < 0 || choice >= k) choice = k - 1;
	if (c[choice].turbo) snprintf(buf, n, "Turbo %s", c[choice].label);
	else snprintf(buf, n, "%s", c[choice].label);
	return buf;
}
