#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "radio_stats.h"

#define CL_HOST "192.168.50.1"
#define CL_CLIENTS 4
#define CL_EVENTS 48
#define CL_POINTS 91
#define CL_PERIOD 2000U
#define CL_PREVIOUS 3
#define CL_MANUAL_CLIPS 4U
#define CL_AUTO_CLIPS 8U
#define CL_CLIPS (CL_MANUAL_CLIPS + CL_AUTO_CLIPS)
#define CL_PRE_MS 12000U
#define CL_POST_MS 8000U
#define CL_NET_FORMAT 5
#define CL_NETWORK_SECONDS 120
#define CL_LAB_SECONDS 240
#define CL_UPDATE_SECONDS 180

// First 74 bytes match 0.2, the first 78 match 0.3/0.4.0 except for the
// version tag. Format 4 appends ht40. Format 5 appends ac. Keep earlier NVS keys intact.
typedef struct {
    char ssid[32], password[41];
    uint8_t channel, profile, legacy, local_only, format, ht40, ac;
} network_t;

enum { PROFILE_BALANCED, PROFILE_STOCK, PROFILE_BURST, PROFILE_TURBO, PROFILE_REALTIME, PROFILE_SPRINT, PROFILE_PACE, PROFILE_COUNT };
static inline bool fast_profile(unsigned p) { return p == PROFILE_SPRINT || p == PROFILE_PACE; }
typedef struct {
    const char *name;
    uint8_t rx_static, rx_dynamic, tx_dynamic, rx_ba;
} tuning_t;
extern const tuning_t tuning[PROFILE_COUNT];
bool valid_network(const network_t *n);
bool valid_channel(unsigned ch);
bool version_newer(const char *next, const char *current);

typedef struct {
    uint32_t id, join, lease;
    uint8_t mac[6];     // volatile lookup only; never serialized
    char ip[16];        // live dashboard only, excluded from shared reports
    int8_t rssi;
    uint8_t phy, misses, weak_count, width;
    uint32_t weak_at;
    bool weak_latched;
} client_t;
typedef struct {
    uint8_t mac[6];
    int8_t rssi;
    uint8_t phy, width;
    bool width_checked;
} reading_t;
typedef struct {
    uint32_t at, id, value;
    const char *name;   // constant strings only
} event_t;
typedef struct {
    uint32_t at, ids[CL_CLIENTS];
    int8_t dbm[CL_CLIENTS];
    uint16_t heap_kib, lag;
    bool measured;
} point_t;
// Persistent evidence has no pointers or device addresses. Zero ms = unknown.
typedef struct {
    uint16_t ms, retry, done, success;
    uint8_t no_mem, timeout;
} tx_span_t;
typedef struct {
    tx_span_t pre, post;
    uint16_t peak_retry, peak_ms, min_kib;
    uint8_t mask, partial, ids[2];
    int8_t weak[2];
} evidence_t;
_Static_assert(sizeof(evidence_t)==32, "on-flash evidence");
enum { CL_FAST_MS=500, CL_FAST_RING=26 };
typedef struct {
    uint32_t at;
    tx_span_t d;
    uint16_t kib;
    uint8_t mask, partial;
} interval_t;
typedef struct {
    uint8_t primary, width, secondary, side;
} radio_observation_t;
// A single 64-byte journal extension. Keep both queue measurements for
// the SAME ~500 ms interval, selected by combined retry delta during dual use.
// mean_us=UINT16_MAX: no valid denominator. seq_max_raw is a cumulative high,
// not a measured interval delay or the time an application waited.
typedef struct {
    uint16_t retry, success, ack, ba, collision, wait_ack, wait_cts, mean_us;
    uint32_t seq_max_raw;
} queue_bin_t;
typedef struct {
    uint32_t at;
    uint16_t ms;
    uint8_t mask, clipped;
    queue_bin_t be, vi;
    uint32_t flash_at;
    uint16_t flash_max_ms, skipped, sample_max_ms;
    uint8_t ids[2], phy[2], protocols, flash_known;
} perf_t;
_Static_assert(sizeof(perf_t)==64 && offsetof(perf_t,flash_at)==48, "peak layout");
// Short aggregate windows survive the longer time-series ring rolling over.
// Never store client addresses or application traffic in a window.
typedef struct {
    uint32_t at, id, value, weakest_id;
    const char *kind;
    uint16_t lowest_heap, worst_lag;
    int8_t weakest_dbm;
    uint8_t before, after, missed;
    bool closed;
    evidence_t tx;
} clip_t;
typedef struct {
    uint32_t boot, uptime, ap, dhcp, two, paired, drops, markers, min_heap;
    uint8_t channel, profile;
} session_t;
typedef struct {
    uint32_t tag, checksum;
    session_t latest[CL_PREVIOUS + 1];
} warm_t;
// Volatile only. Keep the most recent manual mark independent of the rolling ring.
// idle=UINT16_MAX when unknown. Flag bits: 1=RX ok, 2=TX ok, 4=same dual peers.
enum { CL_TX_RING = 16, CL_MARK_SAMPLES = 46 };
typedef struct {
    uint32_t at;
    uint16_t ms, idle, full, fifo, fcs, retry, success;
    uint8_t flags, peers;
} link_bin_t;
typedef struct {
    uint64_t wall_us, idle_us;
    radio_rx_t prev;
    uint32_t cpu_hz, at, ever, windows, gaps, full, fifo, fcs, dual_windows, mark_at;
    uint32_t dual_low_at, dual_busy_windows;
    uint16_t dual_min;
    uint8_t peers, next, count, marked, dual_width[2];
    uint32_t dual_width_at;
    link_bin_t recent[CL_FAST_RING], mark[CL_MARK_SAMPLES];
    bool started, rx_valid, mark_active;
} link_diag_t;
typedef struct {
    uint32_t at;
    radio_stats_t tx;
} tx_point_t;
typedef struct {
    session_t session;
    // Driver-reported limits in 0.25 dBm, zero = unknown. Never inferred conducted power.
    int8_t tx_before, tx_limit, tx_request, tx_live;
    uint32_t live_at;
    link_diag_t link;
    bool tx_rejected, cs_requested, cs_accepted;
    uint8_t tx_count, tx_next;
    tx_point_t tx_points[CL_TX_RING];
    tx_point_t prior;
    radio_detail_t queues;
    perf_t perf;
    interval_t intervals[CL_FAST_RING];
    uint8_t interval_next, interval_count;
    uint32_t last_trigger[3], last_trigger_any;
    radio_observation_t observed;
    uint16_t peak_retry, peak_ms;
    client_t stations[CL_CLIENTS];
    uint32_t ever, count, assigned, events_total, points_total;
    uint32_t read_errors, late_samples, max_lag, last_mark, free_heap, largest;
    event_t events[CL_EVENTS];
    point_t points[CL_POINTS];
    clip_t clips[CL_CLIPS];
    uint32_t auto_total, last_lag_clip, syncs;
    uint8_t prev_macs[CL_CLIENTS][6], prev_count;
    bool safe;
} metrics_t;

void recorder_init(metrics_t *m, warm_t *w, bool retain, uint32_t boot, const network_t *net);
void recorder_sync(const metrics_t *m, warm_t *w, uint32_t at);
void note(metrics_t *m, uint32_t at, const char *kind, uint32_t id, uint32_t value);
void joined(metrics_t *m, uint32_t at, const uint8_t *mac);
void leased(metrics_t *m, uint32_t at, const uint8_t *mac, const char *ip);
void left(metrics_t *m, uint32_t at, const uint8_t *mac, uint32_t reason);
void stopped(metrics_t *m, uint32_t at);
bool mark_event(metrics_t *m, uint32_t at);
void record_link(metrics_t *m, uint32_t at, radio_rx_t rx, uint64_t wall_us, uint64_t idle_us);
void record_detail(metrics_t *m, uint32_t at, radio_detail_t now);
void record_counters(metrics_t *m, uint32_t at, radio_stats_t tx, unsigned free_bytes);
void record_sample(metrics_t *m, uint32_t at, const reading_t *list, int count,
                   unsigned heap, unsigned low, unsigned largest, unsigned lag);

// All fields here are safe for the report, except network.ssid and station.ip,
// which are included in the local /state view only. The serializer has no password field.
typedef struct {
    const char *version, *reset, *slot;
    uint32_t now;
    unsigned channel, width, secondary, protocols, trial, update, lab;
    const char *lab_id;
    const char *radio_reason;
    unsigned raw_side;
    bool serving, five, gateway, legacy, ht40, ac, ready_to_update;
    bool external_scratch;
    uint32_t scratch_bytes;
    const char *local_ssid;
    const metrics_t *data;
    const session_t *previous;
    const struct journal *history;
} view_t;
typedef bool (*emit_fn)(void *arg, const char *data, size_t bytes);
bool serialize_view(const view_t *view, bool shared, emit_fn emit, void *arg);
