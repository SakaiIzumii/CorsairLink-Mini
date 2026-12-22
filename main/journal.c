#include "journal.h"
#include "cl.h"
#include "nvs.h"
#include <string.h>

// One writer (the low-priority application task). Prepare/publish/copy hold
// the existing metrics lock. All NVS work happens outside it, never on Wi-Fi callbacks.
#define LOG_MAGIC 0x314a4c43U
#define NITEMS(a) (sizeof(a)/sizeof((a)[0]))
static const char *const kinds[]={"other","ap","dhcp","join","lease","leave","stop","mark",
    "rescue","full","seen","absent","weak","late","retry","txerr","heap"};
static const char *const resets[]={"other","power","software","brownout","glitch","panic","watchdog"};
static const char *const keys[TRIPS+1]={"j0","j1","j2","j3","j4","j5","j6"};
static struct journal *logbook;
void journal_bind(struct journal *cold){logbook=cold;}
static trip_t stage_log, verify_log;
static uint8_t slots[TRIPS], dest_slot, reset_index;
static uint32_t reserved_trip, last_attempt, refill_at;
static unsigned tokens;
static bool tried, postponing;
static uint32_t postpone_at;

const char *journal_name(unsigned k){return kinds[k<NITEMS(kinds)?k:0];}
const char *journal_reset(unsigned k){return resets[k<NITEMS(resets)?k:0];}
static uint8_t name_index(const char *s,const char *const *names,unsigned n)
{
    for (unsigned i=1;i<n;i++) if (!strcmp(s,names[i])) return (uint8_t)i;
    return 0;
}
// Accidental corruption check, not authentication. NVS also has its own CRC.
static uint32_t log_check(const trip_t *t)
{
    const uint8_t *b=(const uint8_t *)t;
    uint32_t h=2166136261U;
    for (size_t i=0;i<offsetof(trip_t,checksum);i++) h=(h^b[i])*16777619U;
    return h;
}
static bool log_valid(const trip_t *t)
{
    return t->magic==LOG_MAGIC && t->serial && t->trip && t->boot &&
        t->profile<PROFILE_COUNT && valid_channel(t->channel) &&
        t->events<=TRIP_EVENTS && t->clips<=CL_CLIPS && t->points<=TRIP_POINTS &&
        (t->reserved!=EVIDENCE_TAG || (t->events+((t->flags&PERF_FLAG)?PERF_EVENTS:0)<=event_capacity(t->clips) &&
            t->points+((t->flags&PERF_FLAG)?PERF_POINTS:0)<=point_capacity(t->clips))) &&
        t->checksum==log_check(t);
}
static uint32_t successor(uint32_t n){return n==UINT32_MAX?1:n+1;}
// At most one displayed version per trip. The seventh key is always outside
// the displayed set and is the only write target, even across a cold start.
static void publish(const trip_t *v, uint8_t slot)
{
    unsigned n=logbook->count;
    trip_t *list=logbook->list;
    for (unsigned i=0;i<n;i++) {
        if (list[i].trip!=v->trip) continue;
        if ((int32_t)(v->serial-list[i].serial)<=0) return;
        --n;
        memmove(list+i,list+i+1,(n-i)*sizeof(*list));
        memmove(slots+i,slots+i+1,n-i);
        break;
    }
    unsigned at=0;
    while (at<n && (int32_t)(v->serial-list[at].serial)<=0) at++;
    if (at>=TRIPS) return;
    if (n<TRIPS) n++;
    memmove(list+at+1,list+at,(n-at-1)*sizeof(*list));
    memmove(slots+at+1,slots+at,n-at-1);
    list[at]=*v;
    slots[at]=slot;
    logbook->count=n;
}
void journal_init(const char *reason,bool paused)
{
    memset(logbook,0,sizeof(*logbook));
    logbook->paused=paused;
    reset_index=name_index(reason,resets,NITEMS(resets));
    tried=postponing=false; postpone_at=0;
    tokens=6;
    last_attempt=refill_at=0;
    nvs_handle_t h;
    esp_err_t rc=nvs_open("cl_log1",NVS_READONLY,&h);
    if (rc==ESP_OK) {
        for (unsigned i=0;i<NITEMS(keys);i++) {
            size_t n=sizeof(verify_log);
            rc=nvs_get_blob(h,keys[i],&verify_log,&n);
            if (rc==ESP_ERR_NVS_NOT_FOUND) continue;
            if (rc==ESP_ERR_NVS_INVALID_LENGTH || (rc==ESP_OK && (n!=sizeof(verify_log) || !log_valid(&verify_log)))) {
                logbook->skipped++;
                continue;
            }
            if (rc!=ESP_OK) {logbook->error=LOG_READ;break;}
            publish(&verify_log,i);
        }
        nvs_close(h);
    } else if (rc!=ESP_ERR_NVS_NOT_FOUND) logbook->error=LOG_READ;
    reserved_trip=successor(logbook->list[0].trip);
}
void journal_pause(bool paused){logbook->paused=paused;}
void journal_copy(struct journal *d){*d=*logbook;}
static void pack_log(const metrics_t *m,uint32_t now)
{
    const session_t *s=&m->session;
    trip_t *t=&stage_log;
    memset(t,0,sizeof(*t));
    t->magic=LOG_MAGIC; t->serial=successor(logbook->list[0].serial);
    t->trip=reserved_trip; t->reason=reset_index; t->boot=s->boot;
    t->up=now; t->ap=s->ap; t->dhcp=s->dhcp; t->two=s->two; t->paired=s->paired;
    t->drops=s->drops; t->markers=s->markers; t->min_heap=s->min_heap;
    t->max_lag=m->max_lag; t->late=m->late_samples; t->errors=m->read_errors; t->syncs=m->syncs;
    t->nevents=m->events_total; t->automatic=m->auto_total;
    t->channel=s->channel; t->profile=s->profile;
    // Bit 3 was always clear in 0.4.0. Retain the v1 ABI and old records.
    t->flags=network.legacy | (network.local_only<<1) | ((unsigned)m->safe<<2) | (network.ht40<<3) | (network.ac<<4);
    t->reserved=EVIDENCE_TAG;
    for (unsigned i=0;i<CL_CLIPS;i++) {
        const clip_t *c=m->clips+i;
        if (!c->kind) continue;
        memcpy((uint8_t *)t+evidence_offset(t->clips), &c->tx, sizeof(c->tx));
        log_clip_t *p=t->clip+t->clips++;
        p->kind=name_index(c->kind,kinds,NITEMS(kinds));
        p->at=c->at; p->id=c->id; p->value=c->value; p->peer=c->weakest_id;
        p->heap=c->lowest_heap; p->lag=c->worst_lag; p->weak=c->weakest_dbm;
        p->before=c->before; p->after=c->after; p->errors=c->missed; p->complete=c->closed;
    }
    unsigned capacity=point_capacity(t->clips);
    unsigned event_limit=event_capacity(t->clips);
    if (m->perf.mask || m->perf.protocols || m->perf.ids[0]) {
        event_limit-=PERF_EVENTS;
        capacity-=PERF_POINTS;
        t->flags|=PERF_FLAG;
        memcpy((uint8_t *)t+perf_left(t->clips),&m->perf,32);
        memcpy((uint8_t *)t+perf_right(t->clips),(const uint8_t *)&m->perf+32,32);
    }
    t->events=m->events_total<event_limit?m->events_total:event_limit;
    for (unsigned i=0;i<t->events;i++) {
        const event_t *e=&m->events[(m->events_total-t->events+i)%CL_EVENTS];
        t->event[i]=(log_event_t){e->at,e->id,e->value,name_index(e->name,kinds,NITEMS(kinds))};
    }
    tx_point_t empty={0};
    const tx_point_t *p=m->tx_count?&m->tx_points[(m->tx_next+CL_TX_RING-1)%CL_TX_RING]:&empty;
    const radio_stats_t *x=&p->tx;
    tx_log_t saved={p->at,x->retry,x->done,x->success,x->no_mem,x->timeout,
                    x->ac_mask,x->valid,m->tx_before,m->tx_limit,m->observed,m->peak_retry,m->peak_ms};
    memcpy((uint8_t *)t+offsetof(trip_t,point)+TX_LOG_START*sizeof(log_point_t),&saved,sizeof(saved));
    t->points=m->points_total<capacity?m->points_total:capacity;
    for (unsigned i=0;i<t->points;i++) {
        const point_t *p=&m->points[(m->points_total-t->points+i)%CL_POINTS];
        log_point_t *q=t->point+i;
        q->at=p->at; q->heap=p->heap_kib; q->lag=p->lag; q->valid=p->measured;
        for (unsigned j=0;j<CL_CLIENTS;j++) if (p->ids[j]) {
            q->clients++;
            if (p->dbm[j]<q->weakest) q->weakest=p->dbm[j];
        }
    }
}
// If either of the last two short measurements shows a busy air
// interface, yield a non-critical save for at most 20s. The first
// association, a drop, a manual marker and its closure must never wait
// behind this policy. Baseline write budget and error backoff still apply.
static bool burst_recent(const metrics_t *m, uint32_t now)
{
    for (unsigned i=0;i<2 && i<m->interval_count;i++) {
        const interval_t *v=&m->intervals[(m->interval_next+CL_FAST_RING-1-i)%CL_FAST_RING];
        if (!v->mask || v->partial || now-v->at>1000 || v->d.ms<250 || v->d.ms>750) continue;
        if (v->d.retry>=64 || v->d.no_mem || v->d.timeout ||
            v->d.done>=128 || v->d.success>=128) return true;
    }
    return false;
}

bool journal_prepare(const metrics_t *m,uint32_t now)
{
    const trip_t *v=logbook->current?logbook->list:NULL;
    if (logbook->paused || logbook->error==LOG_READ) return false;
    // An idle boot or a single phone reading old reports does not evict a trip.
    bool incident=m->session.markers || m->session.drops || m->auto_total;
    if (!v && !incident && !m->session.two) return false;
    // Use fewer routine flash writes on a busy two-client projection session.
    // First association, incidents and markers retain their original priority.
    bool busy=m->session.profile==PROFILE_TURBO || m->session.profile==PROFILE_REALTIME ||
              fast_profile(m->session.profile);
    uint32_t interval=busy && m->count>=2 ? 900000U : 300000U;
    bool dirty=!v || v->nevents!=m->events_total || v->automatic!=m->auto_total ||
               (m->count && now-v->up>=interval);
    if (!dirty) {
        unsigned j=0;
        for (unsigned i=0;i<CL_CLIPS;i++) {
            const clip_t *c=&m->clips[i];
            if (!c->kind) continue;
            if (j>=v->clips || c->at!=v->clip[j].at || c->closed!=v->clip[j].complete) {
                dirty=true;
                break;
            }
            ++j;
        }
        dirty=dirty || j!=v->clips;
    }
    logbook->waiting=dirty;
    if (!dirty) { postponing=false; return false; }
    // Burst budget: six initial checkpoints, then one credit/minute.
    // No per-sample writes and no retry storm on a full/damaged partition.
    uint32_t fill=(now-refill_at)/60000U;
    if (fill) {
        tokens=tokens+fill>6U?6U:tokens+fill;
        refill_at+=fill*60000U;
    }
    if (!tokens || (tried && now-last_attempt<(logbook->error?60000U:8000U))) return false;
    // A driver trigger alone must not write during the burst or spend two
    // credits (open + closed) per minute. Leave a credit for the user's mark.
    if (v && !logbook->error && v->drops==m->session.drops) {
        unsigned marks=m->session.markers;
        const clip_t *last=marks?&m->clips[(marks-1)%CL_MANUAL_CLIPS]:NULL;
        bool just_closed=last && marks==v->markers && last->closed &&
                         !v->clip[(marks-1)%CL_MANUAL_CLIPS].complete;
        if (marks==v->markers && !just_closed && v->nevents==m->events_total) {
            if (tokens==1) return false;
            for (unsigned i=CL_MANUAL_CLIPS;i<CL_CLIPS;i++) {
                const clip_t *c=&m->clips[i];
                if (c->kind && !c->closed && c->at==m->last_trigger_any &&
                    now-c->at<CL_POST_MS+CL_PERIOD) return false;
            }
        }
        // If only one credit remains, spend it on the complete mark instead.
        if (tokens==1 && last && marks==v->markers+1 && !last->closed &&
            now-last->at<CL_POST_MS+CL_PERIOD) return false;
    }
    if (fast_profile(m->session.profile) && m->count>=2 && v && !logbook->error &&
        v->drops==m->session.drops && v->markers==m->session.markers &&
        (!v->markers || v->clip[(v->markers-1)%CL_MANUAL_CLIPS].complete) &&
        burst_recent(m,now)) {
        if (!postponing) {
            postponing=true;
            postpone_at=now;
            ++logbook->deferred;
        }
        if (now-postpone_at<20000U) return false;
    }
    postponing=false;
    --tokens; tried=true; last_attempt=now;
    uint32_t used_mask=0;
    for (unsigned i=0;i<logbook->count;i++) used_mask|=1U<<slots[i];
    dest_slot=0;
    while (used_mask & (1U<<dest_slot)) dest_slot++;
    pack_log(m,now);
    return true;
}
int journal_save(void)
{
    nvs_stats_t stats;
    if (nvs_get_stats(NULL,&stats)!=ESP_OK) return LOG_IO;
    // Reserve 90+ entries beyond the staged blob for PHY and settings.
    if (stats.available_entries<128) return LOG_SPACE;
    stage_log.checksum=log_check(&stage_log);
    nvs_handle_t h;
    if (nvs_open("cl_log1",NVS_READWRITE,&h)!=ESP_OK) return LOG_IO;
    const char *k=keys[dest_slot];
    esp_err_t rc=nvs_set_blob(h,k,&stage_log,sizeof(stage_log));
    if (rc==ESP_OK) rc=nvs_commit(h);
    size_t n=sizeof(verify_log);
    if (rc==ESP_OK) rc=nvs_get_blob(h,k,&verify_log,&n);
    nvs_close(h);
    if (rc==ESP_ERR_NVS_NOT_ENOUGH_SPACE) return LOG_SPACE;
    return rc==ESP_OK && n==sizeof(stage_log) && log_valid(&verify_log) &&
        !memcmp(&verify_log,&stage_log,n)?LOG_OK:LOG_IO;
}
void journal_finish(int result,uint32_t ms)
{
    logbook->last_ms=ms;
    if (ms>logbook->max_ms) logbook->max_ms=ms;
    logbook->error=result;
    if (result!=LOG_OK) {logbook->failures++;return;}
    publish(&stage_log,dest_slot);
    logbook->current=reserved_trip;
    logbook->writes++;
    logbook->waiting=false;
}
