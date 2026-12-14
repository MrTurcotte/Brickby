/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "boot_history.h"
#include <pthread.h>
#include <sqlite3.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <sys/stat.h>

struct sample { int64_t input_ms, shelf_ms, utc; };

int64_t boot_elapsed_ms(void)
{
    struct timespec t;
    if (clock_gettime(CLOCK_BOOTTIME, &t)) return -1;
    return (int64_t)t.tv_sec * 1000 + t.tv_nsec / 1000000;
}

static bool store_sample(const char *path, const struct sample *s,
                         const char *id, const char *version, const char *slot)
{
    sqlite3 *db = NULL;
    sqlite3_stmt *row = NULL;
    bool ok = false;
    if (sqlite3_open_v2(path, &db, SQLITE_OPEN_READWRITE | SQLITE_OPEN_CREATE |
                        SQLITE_OPEN_NOFOLLOW, NULL) != SQLITE_OK) goto done;
    if (sqlite3_exec(db, "BEGIN IMMEDIATE;"
            "CREATE TABLE IF NOT EXISTS boots(boot_id TEXT NOT NULL UNIQUE,"
            "utc_seconds INTEGER NOT NULL,input_ms INTEGER NOT NULL,"
            "shelf_ms INTEGER NOT NULL,version TEXT NOT NULL,slot TEXT NOT NULL)",
            NULL, NULL, NULL) != SQLITE_OK) goto done;
    if (sqlite3_prepare_v2(db, "INSERT INTO boots VALUES(?,?,?,?,?,?) "
                           "ON CONFLICT(boot_id) DO NOTHING", -1, &row, NULL) != SQLITE_OK ||
        sqlite3_bind_text(row,1,id,-1,SQLITE_STATIC) != SQLITE_OK ||
        sqlite3_bind_int64(row,2,s->utc) != SQLITE_OK ||
        sqlite3_bind_int64(row,3,s->input_ms) != SQLITE_OK ||
        sqlite3_bind_int64(row,4,s->shelf_ms) != SQLITE_OK ||
        sqlite3_bind_text(row,5,version,-1,SQLITE_STATIC) != SQLITE_OK ||
        sqlite3_bind_text(row,6,slot,-1,SQLITE_STATIC) != SQLITE_OK ||
        sqlite3_step(row) != SQLITE_DONE) goto done;
    ok = sqlite3_exec(db, "DELETE FROM boots WHERE rowid IN "
                      "(SELECT rowid FROM boots ORDER BY rowid DESC LIMIT -1 OFFSET 50);"
                      "COMMIT", NULL,NULL,NULL) == SQLITE_OK;
done:
    sqlite3_finalize(row);
    sqlite3_close(db);  /* Rolls back any incomplete transaction. */
    return ok;
}

static bool on_partition(const char *path, const char *device)
{
    struct stat fs, dev;
    return stat(path,&fs)==0 && stat(device,&dev)==0 &&
           S_ISBLK(dev.st_mode) && fs.st_dev==dev.st_rdev;
}

static bool read_line(const char *path, char *buf, int size)
{
    FILE *fp = fopen(path,"re");
    if (!fp) return false;
    bool ok = fgets(buf,size,fp) && strchr(buf,'\n');
    fclose(fp);
    if (ok) buf[strcspn(buf,"\n")]=0;
    return ok && buf[0];
}

static void *record(void *arg)
{
    struct sample s = *(struct sample *)arg;
    free(arg);
    char id[40], version[96];
    const char *slot = on_partition("/","/dev/mmcblk0p2") ? "A" :
                       on_partition("/","/dev/mmcblk0p3") ? "B" : NULL;
    if (slot && on_partition("/var/lib/state","/dev/mmcblk0p4") &&
        read_line("/proc/sys/kernel/random/boot_id",id,sizeof id) && strlen(id)==36 &&
        read_line("/usr/share/tortos/card/Brickby/VERSION",version,sizeof version))
        store_sample("/var/lib/state/brickby-boot-history.sqlite3",&s,id,version,slot);
    return NULL;
}

void boot_history_submit(int64_t input_ms, int64_t shelf_ms)
{
    if (input_ms < 0 || shelf_ms < input_ms) return;
    struct sample *s = malloc(sizeof *s);
    if (!s) return;
    *s = (struct sample){ input_ms, shelf_ms, time(NULL) };
    pthread_t thread;
    if (pthread_create(&thread,NULL,record,s)==0) pthread_detach(thread);
    else free(s);
}
