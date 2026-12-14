#include "ota.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>

#define RELEASE(ID,TAG,DRAFT,PRE) \
    "{\"id\":" #ID ",\"tag_name\":\"" TAG \
    "\",\"draft\":" #DRAFT ",\"prerelease\":" #PRE \
    ",\"published_at\":\"2026-12-07T00:00:00Z\"}"

static bool page(struct ota_release_scan *scan, const char *json)
{
    size_t count = 0;
    return ota_release_page(json, strlen(json), scan, &count);
}

int main(void)
{
    struct ota_release_scan scan = {.floor = 6};

    assert(page(&scan, "["
        RELEASE(1,"r0000000005-old",false,false) ","
        RELEASE(2,"r0000000006-previous",false,false) ","
        RELEASE(3,"r0000000010-preview",false,true) ","
        RELEASE(4,"r0000000011-draft",true,false) ","
        RELEASE(5,"transport-probe",false,false)
        "]"));

    assert(scan.count == 5);
    assert(scan.best_order == 0);
    puts("PASS: floor, drafts, prereleases and noncanonical tags");

    assert(page(&scan, "["
        RELEASE(6,"r0000000009-stable",false,false) ","
        RELEASE(7,"r0000000007-stable",false,false)
        "]"));

    assert(scan.best_order == 9);
    assert(scan.best_id == 6);
    assert(!strcmp(scan.best_tag,"r0000000009-stable"));
    puts("PASS: highest sequence across unsorted releases");

    assert(page(&scan, "["
        RELEASE(8,"r0000000012-stable",false,false)
        "]"));

    assert(scan.best_order == 12);
    assert(scan.best_id == 8);
    puts("PASS: selection across pages");

    assert(!page(&scan, "["
        RELEASE(9,"r0000000013-stable",false,false) ","
        RELEASE(10,"r0000000012-conflict",false,false)
        "]"));

    assert(scan.count == 8);
    assert(scan.best_order == 12);
    puts("PASS: ambiguous sequence rejection is atomic");

    assert(!page(&scan, "["
        RELEASE(8,"r0000000014-duplicate-id",false,false)
        "]"));

    puts("PASS: duplicate release ID rejection");

    assert(!page(&scan, "[{\"id\":20,\"id\":21}]"));
    assert(!page(&scan, "[{}]"));
    assert(!page(&scan, "[]garbage"));

    puts("PASS: malformed metadata rejection");

    assert(page(&scan, "[]"));
    assert(scan.best_order == 12);
    puts("PASS: empty terminal page preserves selection");

    scan.count = OTA_RELEASE_LIMIT;
    assert(!page(&scan, "["
        RELEASE(99,"r0000000099-overflow",false,false)
        "]"));

    puts("PASS: bounded release inventory");
    puts("PASS: release discovery focused tests");
    return 0;
}
