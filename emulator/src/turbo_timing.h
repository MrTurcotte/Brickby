/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef BRICKBY_TURBO_TIMING_H
#define BRICKBY_TURBO_TIMING_H
#include <stdbool.h>
#include <stdint.h>
#define TURBO_MAX 600
static inline bool turbo_number(const char **s, unsigned *out)
{
    unsigned n=0; const char *p=*s;
    if (*p<'0'||*p>'9') return false;
    do { n=n*10+(unsigned)(*p++-'0'); if(n>TURBO_MAX) return false; }
    while(*p>='0'&&*p<='9');
    if(!n) return false;
    *out=n; *s=p; return true;
}
static inline bool turbo_parse(const char *s, unsigned *held, unsigned *released)
{
    unsigned h,r;
    if(!turbo_number(&s,&h)) return false;
    r=h;
    if(*s=='/') { s++; if(!turbo_number(&s,&r)) return false; }
    if(*s) return false;
    *held=h; *released=r; return true;
}
static inline bool turbo_on(uint64_t elapsed,unsigned held,unsigned released)
{ return !held || elapsed % (held+released) < held; }
#endif
