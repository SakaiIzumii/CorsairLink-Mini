#pragma once
#include "model.h"
#include <string.h>

// v1 on-flash ABI: C5 little-endian, no pointers, no addresses, no implicit padding.
enum { TRIPS=6, TRIP_EVENTS=24, TRIP_POINTS=16 };
typedef struct { uint32_t at, id, value, kind; } log_event_t;
typedef struct {
    uint32_t at, id, value, peer;
    uint16_t heap, lag;
    int8_t weak;
    uint8_t before, after, errors, complete, kind, reserved[2];
} log_clip_t;
typedef struct {
    uint32_t at;
    uint16_t heap, lag;
    int8_t weakest;
    uint8_t valid, clients, reserved;
} log_point_t;
typedef struct {
    uint32_t magic, serial, trip, boot, up, ap, dhcp, two, paired, drops, markers, min_heap;
    uint32_t max_lag, late, errors, syncs, nevents, automatic;
    uint8_t channel, profile, flags, reason, events, clips, points, reserved;
    log_event_t event[TRIP_EVENTS];
    log_clip_t clip[CL_CLIPS];
    log_point_t point[TRIP_POINTS];
    uint32_t checksum;
} trip_t;
// The last three point slots hold a compact, pointer-free driver snapshot
// in records marked 0x60 or 0x70. Existing v1 records remain exactly 996 bytes.
enum { TX_LOG_TAG=0x60, EVIDENCE_TAG=0x70, TX_LOG_START=TRIP_POINTS-3 };
typedef struct {
    uint32_t at, retry, done, success, no_mem, timeout;
    uint8_t mask, valid;
    int8_t before, limit;
    radio_observation_t observed;
    uint16_t peak_retry, peak_ms;
} tx_log_t;
_Static_assert(offsetof(tx_log_t,observed)==28 && sizeof(tx_log_t)==3*sizeof(log_point_t), "TX snapshot space");

// Reserve evidence at the unused END of the event/point arrays, never
// overwriting their published prefixes. At most 12 incidents: retain at
// least 6 events and 5 slow samples before 0.8 perf storage (4 and 2
// with it). Always retain the independent final TX snapshot.
enum { EVENT_EVIDENCE=9 };
_Static_assert(sizeof(log_event_t)*2 == sizeof(evidence_t), "event packing");
_Static_assert((CL_CLIPS-EVENT_EVIDENCE)*sizeof(evidence_t)+5*sizeof(log_point_t)
               <= TX_LOG_START*sizeof(log_point_t), "point packing");
static inline unsigned event_capacity(unsigned n)
{
    return TRIP_EVENTS-2*(n<EVENT_EVIDENCE?n:EVENT_EVIDENCE);
}
static inline unsigned point_capacity(unsigned n)
{
    unsigned extra=n>EVENT_EVIDENCE?n-EVENT_EVIDENCE:0;
    return (TX_LOG_START*sizeof(log_point_t)-extra*sizeof(evidence_t))/sizeof(log_point_t);
}
static inline size_t evidence_offset(unsigned j)
{
    if (j<EVENT_EVIDENCE)
        return offsetof(trip_t,event)+sizeof(log_event_t)*TRIP_EVENTS-(j+1)*sizeof(evidence_t);
    return offsetof(trip_t,point)+sizeof(log_point_t)*TX_LOG_START-(j+1-EVENT_EVIDENCE)*sizeof(evidence_t);
}
_Static_assert(sizeof(trip_t)==996 && offsetof(trip_t,checksum)==992, "journal layout");
// 0.8 extension reuses the LAST two otherwise published events and three
// slow point slots if present. No larger blob or extra keys. Old readers
// already honor the shorter published prefixes. Never overlay a 0.7 clip.
enum { PERF_FLAG=32, PERF_EVENTS=2, PERF_POINTS=3 };
_Static_assert(PERF_EVENTS*sizeof(log_event_t)==32 && PERF_POINTS*sizeof(log_point_t)>=32,
               "compact perf space");
static inline size_t perf_left(unsigned n) {
    return offsetof(trip_t,event)+(event_capacity(n)-PERF_EVENTS)*sizeof(log_event_t);
}
static inline size_t perf_right(unsigned n) {
    return offsetof(trip_t,point)+(point_capacity(n)-PERF_POINTS)*sizeof(log_point_t);
}
static inline bool restore_perf(const trip_t *t, perf_t *out) {
    if (t->reserved!=EVIDENCE_TAG || !(t->flags&PERF_FLAG) || t->clips>CL_CLIPS ||
        t->events+PERF_EVENTS>event_capacity(t->clips) ||
        t->points+PERF_POINTS>point_capacity(t->clips)) return false;
    memcpy(out,(const uint8_t *)t+perf_left(t->clips),32);
    memcpy((uint8_t *)out+32,(const uint8_t *)t+perf_right(t->clips),32);
    return true;
}
enum { LOG_OK, LOG_SPACE, LOG_IO, LOG_READ };
struct journal {
    trip_t list[TRIPS];
    uint32_t current, writes, failures, skipped, last_ms, max_ms, deferred;
    uint8_t count, error;
    bool paused, waiting;
};
const char *journal_name(unsigned k);
const char *journal_reset(unsigned k);
void journal_bind(struct journal *cold);
void journal_init(const char *reason, bool paused);
void journal_pause(bool paused);
void journal_copy(struct journal *d);
bool journal_prepare(const metrics_t *m, uint32_t now);
int journal_save(void);
void journal_finish(int result, uint32_t ms);
const char *reset_type(void);
bool log_pause(bool paused);
