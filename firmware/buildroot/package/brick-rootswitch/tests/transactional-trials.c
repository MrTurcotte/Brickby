#define main rootswitch_main
#include "../src/rootswitch.c"
#undef main
#include <assert.h>
int main(void) {
  struct state s={.gen=1,.good='A',.trial='-',.phase="stable",.result="none",.id="-"}, r;
  char b[LIMIT];
  assert(transition(&s,"stage",'A',"test")==-1);
  assert(transition(&s,"stage",'B',"test")==0);
  assert(transition(&s,"confirm",0,"")==-1);
  assert(transition(&s,"attempt",0,"")==0);
  assert(transition(&s,"recover",0,"")==0 && s.good=='A' && s.gen==4 && eq(s.result,"incomplete"));
  assert(transition(&s,"stage",'B',"test")==-1);
  assert(transition(&s,"ack",0,"")==0);
  assert(transition(&s,"stage",'B',"test2")==0);
  assert(transition(&s,"attempt",0,"")==0);
  assert(transition(&s,"confirm",0,"")==0 && s.good=='B' && s.gen==8 && eq(s.result,"success"));
  assert(transition(&s,"ack",0,"")==0);
  assert(transition(&s,"stage",'A',"reverse")==0);
  assert(transition(&s,"attempt",0,"")==0);
  assert(transition(&s,"recover",0,"")==0 && s.good=='B');
  int n=encode(&s,b,sizeof b); assert(n>0 && decode(b,n,&r));
  assert(!decode(b,n-1,&r));
  assert(transition(&s,"ack",0,"")==0);
  assert(transition(&s,"stage",'A',"reverse2")==0);
  assert(transition(&s,"attempt",0,"")==0);
  assert(transition(&s,"confirm",0,"")==0 && s.good=='A');
  puts("PASS: transitions in both directions, incomplete recovery, confirmation, acknowledgement, canonical parsing");
}
