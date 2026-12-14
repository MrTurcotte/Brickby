/* SPDX-License-Identifier: GPL-3.0-or-later */
#define _GNU_SOURCE
#include "install.h"
#include "transaction.h"
#include <sys/file.h>

static const char *receipt(char slot_id)
{
    return slot_id=='A' ? "inventory-A" : "inventory-B";
}

static const char *publication(enum store_result result, const char *failed,
                               const char *uncertain)
{
    return result==STORE_DURABLE ? NULL :
        result==STORE_DURABILITY_UNKNOWN ? uncertain : failed;
}

/* Bounded binary envelope. The body is the untouched BBUP1 manifest,
 * preceded by its 64 raw signature bytes. The regular file size frames it. */
#define META_PREFIX 10U
#define META_BYTES (META_PREFIX + BBUP_SIGNATURE_BYTES + BBUP_MANIFEST_MAX)

static const char *metadata_name(char id)
{
    return id=='A' ? "signed-A" : "signed-B";
}

static enum store_result save_metadata(int dir,char id,const struct bbup_envelope *envelope)
{
    char data[META_BYTES]="BBMETA1\nA\n";
    data[8]=id;
    memcpy(data+META_PREFIX,envelope->signature,BBUP_SIGNATURE_BYTES);
    memcpy(data+META_PREFIX+BBUP_SIGNATURE_BYTES,envelope->manifest,envelope->length);
    return publish_record(dir,metadata_name(id),data,
                          META_PREFIX+BBUP_SIGNATURE_BYTES+envelope->length);
}

static const char *read_metadata(int dir,char id,const struct bbup_policy *policy,
                                 struct bbup_info *info,const struct state *record)
{
    unsigned char data[META_BYTES+1];
    struct stat st;
    size_t offset=0;
    int fd=openat(dir,metadata_name(id),O_RDONLY|O_CLOEXEC|O_NOFOLLOW|O_NONBLOCK);
    if(fd<0) return errno==ENOENT ? "signed-metadata-missing" : "signed-metadata-read";
    if(fstat(fd,&st)<0 || !S_ISREG(st.st_mode) ||
       st.st_size<=(off_t)(META_PREFIX+BBUP_SIGNATURE_BYTES) ||
       st.st_size>(off_t)META_BYTES) {
        close(fd);
        return "signed-metadata-format";
    }
    while(offset<sizeof data) {
        ssize_t n=read(fd,data+offset,sizeof data-offset);
        if(n<0 && errno==EINTR) continue;
        if(n<=0) {
            if(n<0) offset=0;
            break;
        }
        offset+=(size_t)n;
    }
    if(close(fd)<0 || offset!=(size_t)st.st_size) return "signed-metadata-read";
    if(memcmp(data,"BBMETA1\n",8) || data[8]!=id || data[9]!='\n')
        return "signed-metadata-format";
    struct bbup_envelope envelope;
    envelope.length=offset-META_PREFIX-BBUP_SIGNATURE_BYTES;
    memcpy(envelope.signature,data+META_PREFIX,BBUP_SIGNATURE_BYTES);
    memcpy(envelope.manifest,data+META_PREFIX+BBUP_SIGNATURE_BYTES,envelope.length);
    const char *error=bbup_authenticate(&envelope,policy,info);
    if(error) return error;
    if(!eq(record->id,info->release) || !eq(record->expected.version,info->version) ||
       !eq(record->expected.payload,info->payload_id) ||
       !eq(record->expected.image,info->image_sha256))
        return "signed-metadata-identity";
    return NULL;
}

/* Release sequence is a signed fixed-width prefix; version is display-only. */
static uint64_t release_order(const char *release)
{
    if(release[0]!='r' || strspn(release+1,"0123456789")!=10 ||
       release[11]!='-' || !release[12]) return 0;
    uint64_t value=0;
    for(unsigned i=1;i<=10;i++) value=value*10+(unsigned)(release[i]-'0');
    return value;
}

static int gate_enter(int gate)
{
    struct stat st;
    if(flock(gate,LOCK_EX|LOCK_NB)<0) return 0;
    if(fstatat(gate,"armed",&st,AT_SYMLINK_NOFOLLOW)==0 &&
       S_ISREG(st.st_mode) && st.st_size==0)
        return 1;
    flock(gate,LOCK_UN);
    return 0;
}

int brick_latch_shutdown(int gate)
{
    int result;
    do {
        result=flock(gate,LOCK_EX);
    } while(result<0 && errno==EINTR);
    if(result<0) return -1;

    do {
        result=unlinkat(gate,"armed",0);
    } while(result<0 && errno==EINTR);
    if(result<0 && errno!=ENOENT) return -1; /* Retain the exclusive gate. */
    flock(gate,LOCK_UN);
    return 0;
}

static int stable(const struct state *state)
{
    return eq(state->phase,"stable");
}


enum transaction_state {
    TX_UNCERTAIN, TX_STABLE, TX_STAGED, TX_TRIAL, TX_SUCCESS_PENDING, TX_INCOMPLETE_PENDING
};

static enum transaction_state reconcile_locked(int dir,const struct state *current,
                                                const struct bbup_policy *policy,struct state *receipt_out);

/* Caller holds the authoritative state directory lock. Only matching,
 * authenticated, previously confirmed identities may raise the floor. */
static const char *confirmed_floor(int dir,
                                   const struct state *current,
                                   const struct bbup_policy *policy,
                                   uint64_t *floor)
{
    for (char id = 'A'; id <= 'B'; id++) {
        struct state entry;
        struct bbup_info info;

        if (load_record(dir, receipt(id), &entry) != 1 ||
            !has_identity(&entry) ||
            !eq(entry.phase, "attempted") ||
            entry.trial != id ||
            entry.gen + 2 >= current->gen)
            continue;

        uint64_t order = release_order(entry.id);

        /* Legacy non-sequenced inventory cannot establish a floor. */
        if (!order) continue;

        const char *error = read_metadata(dir, id, policy, &info, &entry);
        if (error) return error;

        if (order > *floor) *floor = order;
    }
    return NULL;
}

const char *brick_release_floor(int dir,
                                const struct bbup_policy *policy,
                                const struct install_ops *ops,
                                uint64_t running_order,
                                uint64_t *floor)
{
    if (flock(dir, LOCK_SH | LOCK_NB) < 0)
        return "transaction-busy";

    struct state current;
    const char *error = "transaction-state";

    if (load(dir, &current) == 1 &&
        stable(&current) && eq(current.result, "none") &&
        ops->authorize(ops->context, dir, current.good,
                       current.good == 'A' ? 'B' : 'A')) {
        error = confirmed_floor(dir, &current, policy, &running_order);
        if (!error) *floor = running_order;
    }

    flock(dir, LOCK_UN);
    return error;
}

struct replay {
    const struct install_ops *ops;
    int fd;
    uint64_t offset;
    const char *error;
};

static void progress(struct replay *r, const char *phase)
{
    r->ops->progress(r->ops->context,phase,r->offset);
}

static int sink(void *context, const void *input, size_t bytes)
{
    struct replay *r=context;
    const unsigned char *p=input;
    while(bytes) {
        if(r->ops->cancelled(r->ops->context)) {
            r->error="cancelled";
            return -1;
        }
        ssize_t n=r->ops->write_target(r->ops->context,r->fd,p,bytes);
        if(n<0 && errno==EINTR) continue;
        if(n<=0 || (size_t)n>bytes) {
            r->error="target-write";
            return -1;
        }
        p+=n;
        bytes-=(size_t)n;
        uint64_t previous=r->offset;
        r->offset+=(uint64_t)n;
        if((previous>>24)!=(r->offset>>24)) progress(r,"writing");
    }
    return 0;
}

static const char *readback(struct replay *r, const char *expected)
{
    EVP_MD_CTX *md=EVP_MD_CTX_new();
    _Alignas(4096) unsigned char buffer[65536];
    unsigned char digest[32];
    char hex[65];
    unsigned length;
    const char *error="readback";
    r->offset=0;
    progress(r,"readback");
    if(!md || EVP_DigestInit_ex(md,EVP_sha256(),NULL)!=1) goto out;
    while(r->offset<BBUP_SLOT_BYTES) {
        if(r->ops->cancelled(r->ops->context)) {error="cancelled"; goto out;}
        size_t wanted=sizeof buffer;
        if(BBUP_SLOT_BYTES-r->offset<wanted) wanted=(size_t)(BBUP_SLOT_BYTES-r->offset);
        ssize_t n=r->ops->read_target(r->ops->context,r->fd,buffer,wanted);
        if(n<0 && errno==EINTR) continue;
        if(n<=0 || (size_t)n>wanted || EVP_DigestUpdate(md,buffer,(size_t)n)!=1) goto out;
        uint64_t previous=r->offset;
        r->offset+=(uint64_t)n;
        if((previous>>24)!=(r->offset>>24)) progress(r,"readback");
    }
    if(EVP_DigestFinal_ex(md,digest,&length)!=1 || length!=sizeof digest) goto out;
    for(unsigned i=0;i<sizeof digest;i++) snprintf(hex+i*2,3,"%02x",digest[i]);
    error=eq(hex,expected) ? NULL : "readback-digest";
out:
    EVP_MD_CTX_free(md);
    return error;
}

const char *brick_install_bound(int source, const struct bbup_policy *policy,
                          int gate, int state_dir, const struct install_ops *ops,
                          uint64_t running_order,const char *id,const char *digest)
{
    struct bbup_verified *verified=NULL;
    struct state current, ready, reread;
    char encoded[LIMIT], unchanged[LIMIT], check[LIMIT];
    struct replay r={.ops=ops,.fd=-1};
    int locked=0, gated=0;
    progress(&r,"authenticating");
    const char *error=bbup_prepare_bound(source,policy,&verified,id,digest);
    if(error) return error;
    progress(&r,"verified");
    error="cancelled";
    if(ops->cancelled(ops->context)) goto out;
    error="shutdown-or-busy";
    if(!(gated=gate_enter(gate))) goto out;
    error="transaction-busy";
    if(flock(state_dir,LOCK_EX|LOCK_NB)<0) goto out;
    locked=1;
    error="transaction-state";
    if(load(state_dir,&current)!=1 || !stable(&current) || !eq(current.result,"none")) goto out;
    char target=current.good=='A' ? 'B' : 'A';
    error="target-authorization";
    if(!ops->authorize(ops->context,state_dir,current.good,target)) goto out;
    error="transaction-uncertain";
    if(reconcile_locked(state_dir,&current,policy,NULL)!=TX_STABLE) goto out;

    const struct bbup_info *info=bbup_info(verified);
    error=confirmed_floor(state_dir,&current,policy,&running_order);
    if(error) goto out;
    error="release-order";
    uint64_t new_order=release_order(info->release);
    if(!new_order || new_order<=running_order) goto out;
    struct trial_identity identity={0};
    strcpy(identity.version,info->version);
    strcpy(identity.payload,info->payload_id);
    strcpy(identity.image,info->image_sha256);
    ready=current;
    error="transaction-stage";
    if(current.gen>MAXGEN-4 || verified_stage(&ready,target,info->release,&identity)<0) goto out;
    int size=encode(&ready,encoded,sizeof encoded);
    int original=encode(&current,unchanged,sizeof unchanged);
    if(size<0 || original<0) goto out;

    error="cancelled";
    if(ops->cancelled(ops->context)) goto out;
    progress(&r,"invalidating");
    error=publication(publish_record(state_dir,receipt(target),"BBINV1 invalid\n",15),
                      "invalidation-unpublished","invalidation-uncertain");
    if(error) goto out;
    error="cancelled";
    if(ops->cancelled(ops->context)) goto out;
    error="target-open";
    r.fd=ops->open_target(ops->context,target);
    if(r.fd<0) goto out;
    error="target-authorization";
    if(!ops->authorize(ops->context,state_dir,current.good,target) ||
       !ops->check_target(ops->context,r.fd,target)) goto out;
    progress(&r,"writing");
    error=bbup_replay(verified,sink,&r);
    if(r.error) error=r.error;
    if(error) goto out;
    error="write-length";
    if(r.offset!=BBUP_SLOT_BYTES) goto out;
    error="cancelled";
    if(ops->cancelled(ops->context)) goto out;
    progress(&r,"flushing");
    error="target-flush";
    if(ops->flush_target(ops->context,r.fd)<0 || lseek(r.fd,0,SEEK_SET)!=0) goto out;
    error=readback(&r,info->image_sha256);
    if(error) goto out;
    error="target-authorization";
    if(!ops->authorize(ops->context,state_dir,current.good,target) ||
       !ops->check_target(ops->context,r.fd,target)) goto out;
    error="transaction-changed";
    if(load(state_dir,&reread)!=1 || encode(&reread,check,sizeof check)!=original ||
       memcmp(check,unchanged,(size_t)original)!=0) goto out;
    error="cancelled";
    if(ops->cancelled(ops->context)) goto out;

    error=publication(save_metadata(state_dir,target,bbup_envelope(verified)),
                      "metadata-unpublished","metadata-uncertain");
    if(error) goto out;
    error="cancelled";
    if(ops->cancelled(ops->context)) goto out;

    progress(&r,"staging");
    error=publication(publish_record(state_dir,receipt(target),encoded,(size_t)size),
                      "candidate-unpublished","candidate-uncertain");
    if(error) goto out;
    error="cancelled";
    if(ops->cancelled(ops->context)) goto out;
    error=publication(store(state_dir,&ready),"trial-unpublished","trial-uncertain");
    if(!error) progress(&r,"ready");
out:
    if(r.fd>=0) close(r.fd);
    if(locked) flock(state_dir,LOCK_UN);
    if(gated) flock(gate,LOCK_UN);
    bbup_close(verified);
    return error;
}

const char *brick_install(int source,const struct bbup_policy *policy,
                          int gate,int dir,const struct install_ops *ops,uint64_t order)
{
    return brick_install_bound(source,policy,gate,dir,ops,order,NULL,NULL);
}

const char *brick_install_status(const struct bbup_policy *policy,int dir,const struct install_ops *ops)
{
    struct state current;
    if(flock(dir,LOCK_SH|LOCK_NB)<0) return "transaction-busy";
    const char *error="transaction-state";
    if(load(dir,&current)==1 && stable(&current) && eq(current.result,"none") &&
       ops->authorize(ops->context,dir,current.good,current.good=='A'?'B':'A'))
        error=reconcile_locked(dir,&current,policy,NULL)==TX_STABLE?NULL:"transaction-uncertain";
    flock(dir,LOCK_UN);
    return error;
}

/* The current boot state remains authoritative. A future receipt without
 * the matching boot record can be left by an interrupted publication. */
static int receipt_present(int dir, char id, struct state *entry)
{
    const char *name=receipt(id);
    int present=load_record(dir,name,entry);
    if(present>=0) return present;
    int fd=openat(dir,name,O_RDONLY|O_NONBLOCK|O_NOFOLLOW|O_CLOEXEC);
    char marker[sizeof "BBINV1 invalid\n"];
    struct stat st;
    if(fd<0) return -1;
    int invalid=fstat(fd,&st)==0 && S_ISREG(st.st_mode) && st.st_size==sizeof marker-1 &&
        read(fd,marker,sizeof marker)==sizeof marker-1 &&
        !memcmp(marker,"BBINV1 invalid\n",sizeof marker-1);
    close(fd);
    return invalid?0:-1;
}

/* All callers hold the state lock and have authorized the running slot.
 * Only the boot record can advance a transaction. Receipts may be written
 * first, so check both slots even when the boot generation is unchanged. */
static enum transaction_state reconcile_locked(int dir,const struct state *current,
                                                const struct bbup_policy *policy,struct state *receipt_out)
{
    char good=current->good, other=good=='A'?'B':'A';
    struct state known={0}, candidate={0};
    int have_good=receipt_present(dir,good,&known);
    int have_other=receipt_present(dir,other,&candidate);
    if(have_good<0 || have_other<0 ||
       (have_good && (!has_identity(&known) || known.trial!=good || known.gen>current->gen)) ||
       (have_other && (!has_identity(&candidate) || candidate.trial!=other ||
                       candidate.gen>current->gen)))
        return TX_UNCERTAIN;

    struct bbup_info info;
    if(eq(current->result,"success")) {
        if((have_other && candidate.gen>=current->gen) || !have_good ||
           known.gen+2!=current->gen || !eq(known.id,current->id) ||
           read_metadata(dir,good,policy,&info,&known))
            return TX_UNCERTAIN;
        /* An already promoted receipt is valid even if acknowledgement
         * did not advance the boot record. The retry still hashes the slot. */
        if(receipt_out) *receipt_out=known;
        return TX_SUCCESS_PENDING;
    }

    if(have_good && (!eq(known.phase,"attempted") ||
                     read_metadata(dir,good,policy,&info,&known)))
        return TX_UNCERTAIN;
    if(!stable(current)) {
        int attempted=eq(current->phase,"attempted");
        if(!have_other || !eq(candidate.phase,"ready") ||
           candidate.gen+attempted!=current->gen || !eq(candidate.id,current->id) ||
           memcmp(&candidate.expected,&current->expected,sizeof current->expected) ||
           read_metadata(dir,other,policy,&info,&candidate))
            return TX_UNCERTAIN;
        return attempted?TX_TRIAL:TX_STAGED;
    }

    if(have_other && (candidate.gen>=current->gen ||
       (eq(candidate.phase,"attempted") && candidate.gen+2>=current->gen)))
        return TX_UNCERTAIN;
    if(eq(current->result,"incomplete")) {
        if(have_other && candidate.gen+2==current->gen && !eq(candidate.id,current->id))
            return TX_UNCERTAIN;
        return TX_INCOMPLETE_PENDING;
    }
    if(receipt_out) *receipt_out=have_other?candidate:(struct state){0};
    return TX_STABLE;
}

const char *brick_transaction_status(const struct bbup_policy *policy,int gate,int dir,
                                     const struct install_ops *ops,char active)
{
    static const char *const status[]={
        [TX_UNCERTAIN]="state-uncertain", [TX_STABLE]="state-stable",
        [TX_STAGED]="state-staged", [TX_TRIAL]="state-trial",
        [TX_SUCCESS_PENDING]="state-success-pending", [TX_INCOMPLETE_PENDING]="state-incomplete-pending"
    };
    if(!gate_enter(gate)) return "shutdown-or-busy";
    const char *error="transaction-busy";
    if(flock(dir,LOCK_SH|LOCK_NB)<0) goto out;
    error="transaction-state";
    struct state current;
    if(load(dir,&current)!=1) goto unlock;
    char expected=eq(current.phase,"attempted")?current.trial:current.good;
    if(active!=expected ||
       !ops->authorize(ops->context,dir,active,active=='A'?'B':'A')) goto unlock;

    /* Resolve a visible but previously unsynced rename under the state lock.
     * The query creates and changes no records. */
    if(fsync(dir)<0) {error="transaction-sync"; goto unlock;}
    ops->progress(ops->context,status[reconcile_locked(dir,&current,policy,NULL)],current.gen);
    error=NULL;
unlock:
    flock(dir,LOCK_UN);
out:
    flock(gate,LOCK_UN);
    return error;
}

const char *brick_restore_generation(const struct bbup_policy *policy,int gate,int state_dir,
                                     const struct install_ops *ops,int inspect_only,unsigned generation)
{
    struct state current, previous, ready, reread;
    struct bbup_info info;
    struct replay r={.ops=ops,.fd=-1};
    char original[LIMIT], check[LIMIT];
    const char *error="shutdown-or-busy";
    if(!gate_enter(gate)) return error;
    error="transaction-busy";
    if(flock(state_dir,LOCK_EX|LOCK_NB)<0) goto out;
    error="transaction-state";
    if(load(state_dir,&current)!=1 || !stable(&current) || !eq(current.result,"none") ||
       current.gen>MAXGEN-4) goto unlock;
    error="transaction-changed";
    if(generation && current.gen!=generation) goto unlock;
    char target=current.good=='A' ? 'B' : 'A';
    error="target-authorization";
    if(!ops->authorize(ops->context,state_dir,current.good,target)) goto unlock;
    error="transaction-uncertain";
    if(reconcile_locked(state_dir,&current,policy,&previous)!=TX_STABLE) goto unlock;
    error="restore-not-confirmed";
    if(!eq(previous.phase,"attempted")) goto unlock;

    progress(&r,"restore-authenticating");
    error=read_metadata(state_dir,target,policy,&info,&previous);
    if(error) goto unlock;
    error="cancelled";
    if(ops->cancelled(ops->context)) goto unlock;
    error=NULL;
    ops->previous_version(ops->context,info.version);
    if(inspect_only) {
        progress(&r,"restore-eligible");
        goto unlock;
    }

    error="restore-open";
    r.fd=ops->open_previous(ops->context,target);
    if(r.fd<0) goto unlock;
    error="target-authorization";
    if(!ops->authorize(ops->context,state_dir,current.good,target) ||
       !ops->check_target(ops->context,r.fd,target)) goto unlock;
    error=readback(&r,info.image_sha256);
    if(error) goto unlock;
    error="target-authorization";
    if(!ops->authorize(ops->context,state_dir,current.good,target) ||
       !ops->check_target(ops->context,r.fd,target)) goto unlock;
    int length=encode(&current,original,sizeof original);
    error="transaction-changed";
    if(length<0 || load(state_dir,&reread)!=1 || encode(&reread,check,sizeof check)!=length ||
       memcmp(original,check,(size_t)length)) goto unlock;
    error="cancelled";
    if(ops->cancelled(ops->context)) goto unlock;

    ready=current;
    error="transaction-stage";
    if(verified_stage(&ready,target,previous.id,&previous.expected)<0) goto unlock;
    int size=encode(&ready,check,sizeof check);
    if(size<0) goto unlock;
    /* Demote before staging. If a publication is interrupted or the
     * subsequent trial fails, the old confirmation cannot be reused. */
    progress(&r,"staging");
    error=publication(publish_record(state_dir,receipt(target),check,(size_t)size),
                      "candidate-unpublished","candidate-uncertain");
    if(error) goto unlock;
    error="cancelled";
    if(ops->cancelled(ops->context)) goto unlock;
    error=publication(store(state_dir,&ready),"trial-unpublished","trial-uncertain");
    if(!error) progress(&r,"ready");
unlock:
    if(r.fd>=0) close(r.fd);
    flock(state_dir,LOCK_UN);
out:
    flock(gate,LOCK_UN);
    return error;
}

const char *brick_restore(const struct bbup_policy *policy,int gate,int dir,
                          const struct install_ops *ops,int inspect_only)
{
    return brick_restore_generation(policy,gate,dir,ops,inspect_only,0);
}

const char *brick_acknowledge_generation(const struct bbup_policy *policy,int gate,int state_dir,
                                         const struct install_ops *ops,unsigned generation)
{
    struct state current, candidate;
    const char *error="shutdown-or-busy";
    if(!gate_enter(gate)) return error;
    error="transaction-busy";
    if(flock(state_dir,LOCK_EX|LOCK_NB)<0) goto out;
    error="transaction-state";
    if(load(state_dir,&current)!=1 || !stable(&current) ||
       !ops->authorize(ops->context,state_dir,current.good,current.good=='A'?'B':'A'))
        goto unlock;

    error="transaction-changed";
    if(generation && current.gen!=generation) goto unlock;
    enum transaction_state status=reconcile_locked(state_dir,&current,policy,&candidate);
    error="transaction-uncertain";
    if(status==TX_UNCERTAIN) goto unlock;
    error="transaction-state";
    if(status!=TX_SUCCESS_PENDING && status!=TX_INCOMPLETE_PENDING) goto unlock;
    const char *name=receipt(current.good);
    if(generation) ops->progress(ops->context,"acknowledging",0);
    if(ops->cancelled(ops->context)) {error="cancelled"; goto unlock;}
    if(status==TX_SUCCESS_PENDING) {
        /* Stable BBAB1 success no longer contains the expected digest. Bind
         * this receipt to actual bytes, including on an acknowledgement retry. */
        struct replay r={.ops=ops,.fd=ops->open_confirmed(ops->context,current.good)};
        error="confirmed-open";
        if(r.fd<0) goto unlock;
        error=readback(&r,candidate.expected.image);
        close(r.fd);
        if(error) goto unlock;
        if(ops->cancelled(ops->context)) {error="cancelled"; goto unlock;}
        if(eq(candidate.phase,"ready")) {
            char encoded[LIMIT];
            strcpy(candidate.phase,"attempted"); /* Inventory marker, never boot state. */
            int size=encode(&candidate,encoded,sizeof encoded);
            error="inventory-encode";
            if(size<0) goto unlock;
            error=publication(publish_record(state_dir,name,encoded,(size_t)size),
                              "promotion-unpublished","promotion-uncertain");
            if(error) goto unlock;
        }
    }
    /* A retry after uncertain promotion must establish receipt durability
     * before the authoritative update ID can be erased. */
    error="inventory-sync";
    if(fsync(state_dir)<0) goto unlock;
    error="transaction-state";
    if(transition(&current,"ack",0,"")<0) goto unlock;
    error=publication(store(state_dir,&current),"ack-unpublished","ack-uncertain");
unlock:
    flock(state_dir,LOCK_UN);
out:
    flock(gate,LOCK_UN);
    return error;
}

const char *brick_acknowledge(const struct bbup_policy *policy,int gate,int state_dir,
                              const struct install_ops *ops)
{
    return brick_acknowledge_generation(policy,gate,state_dir,ops,0);
}

static const char *classification(int dir,const struct state *state,char id)
{
    struct state entry;
    if(state->good==id) return "known-good";
    if(load_record(dir,receipt(id),&entry)!=1 || !has_identity(&entry) ||
       entry.trial!=id || entry.gen>=MAXGEN-1) return "invalid-or-unknown";

    if(eq(entry.phase,"attempted") && entry.gen+2<state->gen)
        return "previous-confirmed";
    if(!eq(entry.phase,"ready")) return "invalid-or-unknown";

    if(state->trial==id && eq(state->id,entry.id) &&
       !memcmp(&state->expected,&entry.expected,sizeof entry.expected) &&
       (state->gen==entry.gen || state->gen==entry.gen+1))
        return "unconfirmed";
    if(stable(state) && state->gen+1==entry.gen) return "verified-unstaged";
    if(stable(state) && eq(state->result,"incomplete") &&
       state->gen==entry.gen+2 && eq(state->id,entry.id)) return "failed-trial";
    return "invalid-or-unknown";
}

const char *brick_inventory(int state_dir,const struct install_ops *ops)
{
    struct state current;
    if(flock(state_dir,LOCK_SH|LOCK_NB)<0) return "transaction-busy";
    const char *error="transaction-state";
    /* Live authorization refuses a booted trial: active is not known-good. */
    if(load(state_dir,&current)==1 && !eq(current.phase,"attempted") &&
       ops->authorize(ops->context,state_dir,current.good,current.good=='A'?'B':'A')) {
        for(char id='A';id<='B';id++) {
            char phase[40];
            snprintf(phase,sizeof phase,"slot-%c-%s",id,classification(state_dir,&current,id));
            ops->progress(ops->context,phase,0);
        }
        error=NULL;
    }
    flock(state_dir,LOCK_UN);
    return error;
}
