/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Host-only inventory encoder. No state directory or state-write interface. */
#define _GNU_SOURCE
#include "transaction.h"

int main(int argc,char **argv)
{
    char record[LIMIT], canonical[LIMIT];
    struct state receipt={.gen=1,.good='B',.trial='A',
                          .phase="attempted",.result="pending"}, replay;
    if(argc!=5 || strlen(argv[1])>=sizeof receipt.id ||
       strlen(argv[2])>=sizeof receipt.expected.version ||
       strlen(argv[3])!=64 || strlen(argv[4])!=64) return 1;
    strcpy(receipt.id,argv[1]);
    strcpy(receipt.expected.version,argv[2]);
    strcpy(receipt.expected.payload,argv[3]);
    strcpy(receipt.expected.image,argv[4]);
    int n=encode(&receipt,record,sizeof record);
    if(n<0 || !decode(record,(size_t)n,&replay) || !has_identity(&replay) ||
       encode(&replay,canonical,sizeof canonical)!=n ||
       memcmp(record,canonical,(size_t)n)) return 1;
    return fwrite(record,1,(size_t)n,stdout)!=(size_t)n || fflush(stdout)!=0;
}
