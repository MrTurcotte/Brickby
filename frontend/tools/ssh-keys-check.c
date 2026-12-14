/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "../src/ssh_keys.h"
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
static void write_file(const char *path, const char *s)
{
    FILE *f = fopen(path, "w"); assert(f); assert(fputs(s, f) >= 0); assert(!fclose(f));
}
static void read_file(const char *path, char *s, size_t n)
{
    FILE *f = fopen(path, "r"); assert(f); size_t k = fread(s, 1, n-1, f); assert(!ferror(f)); s[k]=0; fclose(f);
}
int main(void)
{
    char dir[] = "/tmp/brickby-ssh-keys-XXXXXX";
    assert(mkdtemp(dir));
    char auth[256], pub[256], bad[256], dup[256], link[256], other[256], script[256], buf[8192];
    snprintf(auth,sizeof auth,"%s/authorized_keys",dir);
    snprintf(pub,sizeof pub,"%s/a.pub",dir);
    snprintf(bad,sizeof bad,"%s/bad.pub",dir);
    snprintf(dup,sizeof dup,"%s/dup.pub",dir);
    snprintf(link,sizeof link,"%s/link.pub",dir);
    snprintf(other,sizeof other,"%s/ignore",dir);
    snprintf(script,sizeof script,"%s/host",dir);
    /* Deterministic public fixtures: SHA256 independently generated from the
     * wire blob, not from its base64 text. No private keys in this test. */
    const char *a = "ssh-ed25519 AAAAC3NzaC1lZDI1NTE5AAAAIAABAgMEBQYHCAkKCwwNDg8QERITFBUWFxgZGhscHR4f first";
    const char *b = "ssh-ed25519 AAAAC3NzaC1lZDI1NTE5AAAAIB8eHRwbGhkYFxYVFBMSERAPDg0MCwoJCAcGBQQDAgEA second";
    ssh_key ka,kb,k; ssh_keys *keys=calloc(1,sizeof *keys); assert(keys);
    assert(ssh_key_parse(a,&ka)); assert(ssh_key_parse(b,&kb));
    assert(!strcmp(ka.fingerprint,"SHA256:ZkAslGjFiUHdGf/WUL8rQvkib4PTvQatUV0OUQSncCA"));
    assert(!strcmp(kb.fingerprint,"SHA256:oIVTIburEfZKUwOmv9YkLGMk4rLhYLrW27NcxmLbxTU"));
    assert(!ssh_key_parse("ssh-ed25519 AAAA",&k));
    assert(!ssh_key_parse("ssh-rsa AAAAC3NzaC1lZDI1NTE5AAAAIAABAgMEBQYHCAkKCwwNDg8QERITFBUWFxgZGhscHR4f",&k));
    assert(!ssh_key_parse("command=\"foo\" ssh-ed25519 AAAAC3NzaC1lZDI1NTE5AAAAIAABAgMEBQYHCAkKCwwNDg8QERITFBUWFxgZGhscHR4f",&k));
    assert(!ssh_key_parse("ssh-ed25519 AAAAC3NzaC1lZDI1NTE5AAAAIAABAgMEBQYHCAkKCwwNDg8QERITFBUWFxgZGhscHR4f\nsecond",&k));
    write_file(auth,"# retained comment\n");
    assert(ssh_keys_load(dir,keys)==SSH_KEYS_OK && !keys->count);
    assert(ssh_keys_add(dir,&ka)==SSH_KEYS_OK);
    assert(ssh_keys_add(dir,&ka)==SSH_KEYS_DUPLICATE);
    assert(ssh_keys_remove(dir,ka.fingerprint,true)==SSH_KEYS_LAST);
    assert(ssh_keys_add(dir,&kb)==SSH_KEYS_OK);
    struct stat st; assert(!stat(auth,&st) && (st.st_mode&0777)==0600);
    assert(ssh_keys_load(dir,keys)==SSH_KEYS_OK && keys->count==2);
    assert(ssh_keys_remove(dir,ka.fingerprint,true)==SSH_KEYS_OK);
    assert(ssh_keys_remove(dir,ka.fingerprint,false)==SSH_KEYS_MISSING);
    assert(ssh_keys_remove(dir,kb.fingerprint,true)==SSH_KEYS_LAST);
    read_file(auth,buf,sizeof buf); assert(strstr(buf,"# retained comment\n") && strstr(buf,b) && !strstr(buf,a));
    assert(ssh_keys_remove(dir,kb.fingerprint,false)==SSH_KEYS_OK);
    assert(ssh_keys_load(dir,keys)==SSH_KEYS_OK && !keys->count);
    write_file(auth,"unsupported entry\n");
    assert(ssh_keys_add(dir,&ka)==SSH_KEYS_INVALID);
    read_file(auth,buf,sizeof buf); assert(!strcmp(buf,"unsupported entry\n"));
    write_file(pub,a); write_file(dup,a); write_file(bad,"invalid"); write_file(other,b);
    assert(!symlink(pub,link)); unsigned skipped;
    assert(ssh_keys_scan(dir,keys,&skipped)==SSH_KEYS_OK && keys->count==1 && skipped==3);
    snprintf(buf,sizeof buf,"#!/bin/sh\nprintf '%%s\\n' '%s'\n",a); write_file(script,buf); assert(!chmod(script,0700));
    char fp[SSH_FP_SIZE]; assert(ssh_keys_host(script,"unused",fp) && !strcmp(fp,ka.fingerprint));
    assert(!ssh_keys_host("/no/such/tool","unused",fp));
    assert(!unlink(auth) && !unlink(pub) && !unlink(dup) && !unlink(bad) && !unlink(link) && !unlink(other) && !unlink(script) && !rmdir(dir));
    free(keys); puts("SSH key management: all passed");
}
