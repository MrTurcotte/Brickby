#include "../boot_history.c"
#include <assert.h>
int main(int argc, char **argv)
{
    assert(argc==2);
    const char *db=argv[1];
    struct sample s={1601,2002,1000};
    assert(boot_elapsed_ms()>=0);
    for (int i=0; i<55; i++) {
        char id[40];
        snprintf(id,sizeof id,"00000000-0000-4000-8000-%012d",i);
        s.utc--; /* RTC goes backwards. */
        assert(store_sample(db,&s,id,"build1",i%2?"A":"B"));
    }
    assert(store_sample(db,&s,"00000000-0000-4000-8000-000000000005","changed","B"));
    sqlite3 *conn;
    assert(sqlite3_open(db,&conn)==SQLITE_OK);
    sqlite3_stmt *q;
    assert(sqlite3_prepare_v2(conn,"SELECT COUNT(*),MIN(rowid),MAX(rowid),"
        "SUM(version='build1'),SUM(input_ms=1601 AND shelf_ms=2002),SUM(slot='A'),MIN(utc_seconds)"
        " FROM boots",-1,&q,NULL)==SQLITE_OK);
    assert(sqlite3_step(q)==SQLITE_ROW);
    int expected[]={50,6,55,50,50,25,945};
    for(int i=0;i<7;i++) assert(sqlite3_column_int(q,i)==expected[i]);
    sqlite3_finalize(q);
    assert(sqlite3_exec(conn,"BEGIN IMMEDIATE",NULL,NULL,NULL)==SQLITE_OK);
    assert(!store_sample(db,&s,"blocked","x","B"));
    sqlite3_close(conn);
    assert(!store_sample("/dev/null/invalid",&s,"bad","x","A"));
    puts("PASS timestamp, both elapsed fields, slots, version, rollback of RTC, retention, deduplication, contention and write failure");
}
