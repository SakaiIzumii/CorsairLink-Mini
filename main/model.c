#include "model.h"
#include <string.h>

const tuning_t tuning[PROFILE_COUNT] = {
    [PROFILE_BALANCED] = {"balanced", 16, 40, 40, 12},
    [PROFILE_STOCK]    = {"stock",    10, 32, 32,  6},
    [PROFILE_BURST]    = {"burst",    22, 48, 48, 22},
    // Dynamic RX/TX values are caps, not statically reserved copies of every packet.
    [PROFILE_TURBO]    = {"turbo",    25, 64, 64, 25},
    // Keep RX burst headroom. Limit dynamic TX allocations, not an airtime guarantee.
    [PROFILE_REALTIME] = {"realtime", 25, 64, 40, 25},
    // Dedicated two-peer AP: reserve five more hardware RX slots, while
    // leaving TX bounded for display freshness instead of maximum backlog.
    [PROFILE_SPRINT]   = {"sprint",   30, 80, 48, 30},
    // One variable vs sprint: bound TX allocations. Not a fixed queue depth.
    [PROFILE_PACE]     = {"pace",     30, 80, 40, 30}
};
_Static_assert(offsetof(network_t, profile) == 74, "0.2 compatibility");
_Static_assert(offsetof(network_t, ht40) == 78, "0.3 and 0.4.0 compatibility");
_Static_assert(offsetof(network_t, ac) == 79, "0.7 compatibility");
_Static_assert(sizeof(network_t) == 80, "stored layout changed");

static bool safe_chars(const char *s, size_t cap, size_t min)
{
    size_t n = 0;
    for (; n < cap && s[n]; n++) {
        char c = s[n];
        if (!(c >= '0' && c <= '9') && !(c >= 'A' && c <= 'Z') &&
            !(c >= 'a' && c <= 'z') && c != '_' && c != '-') return false;
    }
    return n >= min && n < cap;
}

bool valid_channel(unsigned ch)
{
    return ch == 149 || ch == 153 || ch == 157 || ch == 161;
}

bool valid_network(const network_t *n)
{
    return n && n->format == CL_NET_FORMAT && n->profile < PROFILE_COUNT &&
           n->legacy <= 1 && n->ht40 <= n->legacy && n->local_only <= 1 &&
           n->ac <= 1 && !(n->ac && n->legacy) && valid_channel(n->channel) &&
           safe_chars(n->ssid, sizeof(n->ssid), 1) &&
           safe_chars(n->password, sizeof(n->password), 8);
}

// Strict three-component releases. No suffixes, negative numbers or partial parses.
static bool release_number(const char *s, uint32_t *out)
{
    uint32_t value = 0;
    if (!s) return false;
    for (unsigned i = 0; i < 3; i++) {
        unsigned part = 0, digits = 0;
        while (*s >= '0' && *s <= '9') {
            if (digits == 3 || (digits == 1 && !part)) return false;
            digits++;
            part = part * 10U + (unsigned)(*s++ - '0');
        }
        if (!digits || *s != (i == 2 ? '\0' : '.')) return false;
        if (i != 2) s++;
        value = value * 1000U + part;
    }
    *out = value;
    return true;
}
bool version_newer(const char *next, const char *current)
{
    uint32_t a, b;
    return release_number(next, &a) && release_number(current, &b) && a > b;
}

#define WARM_TAG 0x33434c4bU
// Only an accidental corruption check on RTC scratch data, not an authenticity check.
static uint32_t warm_check(const warm_t *w)
{
    const unsigned char *p = (const unsigned char *)w->latest;
    uint32_t h = 2166136261U;
    for (size_t i = 0; i < sizeof(w->latest); ++i) h = (h ^ p[i]) * 16777619U;
    return h;
}
void recorder_sync(const metrics_t *m, warm_t *w, uint32_t at)
{
    w->latest[0] = m->session;
    w->latest[0].uptime = at;
    w->checksum = warm_check(w);
    w->tag = WARM_TAG;
}

void recorder_init(metrics_t *m, warm_t *w, bool retain, uint32_t boot, const network_t *net)
{
    memset(m, 0, sizeof(*m));
    if (retain && w->tag == WARM_TAG && w->checksum == warm_check(w)) {
        memmove(w->latest + 1, w->latest, sizeof(session_t) * CL_PREVIOUS);
    } else {
        memset(w, 0, sizeof(*w));
    }
    m->session.boot = boot ? boot : 1;
    m->session.channel = net->channel;
    m->session.profile = net->profile;
    recorder_sync(m, w, 0);
}

void note(metrics_t *m, uint32_t at, const char *kind, uint32_t id, uint32_t value)
{
    m->events[m->events_total++ % CL_EVENTS] = (event_t){at, id, value, kind};
}
static client_t *find(metrics_t *m, const uint8_t *mac)
{
    for (unsigned i = 0; i < CL_CLIENTS; ++i) {
        client_t *s = &m->stations[i];
        if (s->id && !memcmp(s->mac, mac, 6)) return s;
    }
    return NULL;
}
// Overview samples expire after ~3 minutes. Keep small independent summaries
// of the latest 4 manual and 8 automatic incidents, not raw packets.
static uint16_t bounded(uint32_t value, uint16_t limit, uint8_t *partial)
{
    if (value <= limit) return (uint16_t)value;
    *partial = 1;
    return limit;
}

// Assign each measured interval by its END timestamp: (T-12s,T], (T,T+8s].
// The interval crossing a manual mark is counted once, never interpolated.
static void accumulate(evidence_t *e, const interval_t *v, bool before)
{
    if (v->kib < e->min_kib) e->min_kib = v->kib;
    if (!v->mask || !v->d.ms || (e->mask && e->mask != v->mask)) {
        e->partial = 1;
        return;
    }
    e->mask = v->mask;
    e->partial |= v->partial;
    tx_span_t *sum = before ? &e->pre : &e->post;
    sum->ms = bounded(sum->ms + v->d.ms, UINT16_MAX, &e->partial);
    sum->retry = bounded(sum->retry + v->d.retry, UINT16_MAX, &e->partial);
    sum->done = bounded(sum->done + v->d.done, UINT16_MAX, &e->partial);
    sum->success = bounded(sum->success + v->d.success, UINT16_MAX, &e->partial);
    sum->no_mem = bounded(sum->no_mem + v->d.no_mem, UINT8_MAX, &e->partial);
    sum->timeout = bounded(sum->timeout + v->d.timeout, UINT8_MAX, &e->partial);
    if (v->d.retry > e->peak_retry) {
        e->peak_retry = v->d.retry;
        e->peak_ms = v->d.ms;
    }
}
static void fold(clip_t *c, const point_t *p, bool before)
{
    if (before) ++c->before; else ++c->after;
    if (c->before + c->after == 1 || p->heap_kib < c->lowest_heap) c->lowest_heap = p->heap_kib;
    if (p->lag > c->worst_lag) c->worst_lag = p->lag;
    if (!p->measured) { ++c->missed; return; }
    for (unsigned j = 0; j < CL_CLIENTS; ++j) {
        // Two independent peer minima, using only stable per-boot connection IDs.
        if (p->ids[j] && p->dbm[j] < 0) {
            unsigned slot = 0;
            while (slot < 2 && c->tx.ids[slot] && c->tx.ids[slot] != p->ids[j]) ++slot;
            if (slot < 2 && p->ids[j] <= UINT8_MAX) {
                c->tx.ids[slot] = (uint8_t)p->ids[j];
                if (p->dbm[j] < c->tx.weak[slot]) c->tx.weak[slot] = p->dbm[j];
            } else c->tx.partial = 1;
        }
        if (p->ids[j] && p->dbm[j] < c->weakest_dbm) {
            c->weakest_dbm = p->dbm[j];
            c->weakest_id = p->ids[j];
        }
    }
}

static void clip(metrics_t *m, uint32_t at, const char *kind, uint32_t id,
                 uint32_t value, bool manual)
{
    unsigned index = manual ? (value - 1U) % CL_MANUAL_CLIPS :
                              CL_MANUAL_CLIPS + m->auto_total++ % CL_AUTO_CLIPS;
    clip_t *c = &m->clips[index];
    *c = (clip_t){.at=at, .kind=kind, .id=id, .value=value};
    c->tx.min_kib = UINT16_MAX;
    for (unsigned j = 0; j < m->interval_count; ++j) {
        const interval_t *v = &m->intervals[(m->interval_next + CL_FAST_RING - 1U - j) % CL_FAST_RING];
        if (at - v->at >= CL_PRE_MS) break;
        accumulate(&c->tx, v, true);
    }
    if (c->tx.pre.ms + CL_FAST_MS < CL_PRE_MS) c->tx.partial = 1;
    unsigned n = m->points_total < CL_POINTS ? m->points_total : CL_POINTS;
    for (unsigned j = 0; j < n; ++j) {
        const point_t *p = &m->points[(m->points_total - 1U - j) % CL_POINTS];
        if ((uint32_t)(at - p->at) > CL_PRE_MS) break;
        fold(c, p, true);
    }
}
static void advance_clips(metrics_t *m, const point_t *p)
{
    for (unsigned i = 0; i < CL_CLIPS; ++i) {
        clip_t *c = &m->clips[i];
        if (!c->kind || c->closed) continue;
        uint32_t delta = p->at - c->at;
        if (delta <= CL_POST_MS) fold(c, p, delta == 0);
        if (delta >= CL_POST_MS) {
            c->closed = true;
            if (c->tx.post.ms + CL_FAST_MS < CL_POST_MS) c->tx.partial = 1;
        }
    }
}

// Use modulo arithmetic only on consecutive, comparable driver reads.
// Reject implausible resets instead of fabricating a large peak.
static bool queue_delta(queue_bin_t *out, const radio_ac_t *a, const radio_ac_t *b,
                        uint8_t *clipped)
{
    if (b->retry-a->retry>UINT16_MAX || b->success-a->success>UINT16_MAX ||
        b->ack-a->ack>UINT16_MAX || b->ba-a->ba>UINT16_MAX ||
        b->collision-a->collision>UINT16_MAX || b->wait_ack-a->wait_ack>UINT16_MAX ||
        b->wait_cts-a->wait_cts>UINT16_MAX || b->attempts-a->attempts>UINT16_MAX) return false;
    uint32_t attempts=b->attempts-a->attempts, us=b->total_rtt-a->total_rtt;
    *out=(queue_bin_t){
        .retry=b->retry-a->retry, .success=b->success-a->success,
        .ack=b->ack-a->ack, .ba=b->ba-a->ba, .collision=b->collision-a->collision,
        .wait_ack=b->wait_ack-a->wait_ack, .wait_cts=b->wait_cts-a->wait_cts,
        .seq_max_raw=b->seq_max, .mean_us=UINT16_MAX
    };
    // Per-attempt driver time; do not report a reset / zero as a fast link.
    if (attempts && us && us<=10000000U)
        out->mean_us=bounded(us/attempts,UINT16_MAX-1,clipped);
    return true;
}

// Called immediately BEFORE record_counters using its same sample timestamp.
// No new driver reads, hooks, timers or flash transactions.
void record_detail(metrics_t *m, uint32_t at, radio_detail_t now)
{
    uint32_t ms=at-m->prior.at;
    if (!ms && m->prior.tx.valid) return;
    radio_detail_t old=m->queues;
    m->queues=now;
    if (!now.mask || now.mask!=old.mask || (now.mask & ~6U) ||
        m->count<2 || ms<250 || ms>750 || !m->prior.tx.valid ||
        m->prior.tx.ac_mask!=now.mask) return;
    perf_t *p=&m->perf;
    uint32_t rb=now.be.retry-old.be.retry, rv=now.vi.retry-old.vi.retry;
    if (rb>65535 || rv>65535 || rb+rv>65535 ||
        rb+rv<=(uint32_t)p->be.retry+p->vi.retry) return;
    uint8_t clipped=0;
    queue_bin_t be={0},vi={0};
    if ((now.mask&4) && !queue_delta(&be,&old.be,&now.be,&clipped)) return;
    if ((now.mask&2) && !queue_delta(&vi,&old.vi,&now.vi,&clipped)) return;
    p->at=at; p->ms=ms; p->mask=now.mask; p->clipped=clipped;
    p->be=be; p->vi=vi;
}

// Differences are valid only across consecutive compatible driver reads.
// Unsigned subtraction permits a genuine 32-bit wrap; reject implausible jumps
// (driver reset) rather than logging billions of phantom retries.
void record_counters(metrics_t *m, uint32_t at, radio_stats_t tx, unsigned free_bytes)
{
    tx_point_t prev = m->prior;
    uint32_t elapsed = at - prev.at;
    // A duplicate timestamp must not discard the baseline, nor lose counts.
    if (!elapsed && prev.tx.valid) return;
    m->prior = (tx_point_t){at, tx};
    if (!elapsed) return;
    interval_t *v = &m->intervals[m->interval_next];
    m->interval_next = (m->interval_next + 1) % CL_FAST_RING;
    if (m->interval_count < CL_FAST_RING) ++m->interval_count;
    *v = (interval_t){.at=at, .kib=(uint16_t)(free_bytes/1024U)};
    uint32_t r = tx.retry - prev.tx.retry, d = tx.done - prev.tx.done;
    uint32_t s = tx.success - prev.tx.success;
    uint32_t mem = tx.no_mem - prev.tx.no_mem, timeout = tx.timeout - prev.tx.timeout;
    if (tx.valid && prev.tx.valid && tx.ac_mask && tx.ac_mask == prev.tx.ac_mask &&
        elapsed <= CL_PERIOD+250U && r<=65535 && d<=65535 && s<=65535 && mem<=65535 && timeout<=65535) {
        v->mask=tx.ac_mask;
        v->d=(tx_span_t){.ms=elapsed, .retry=r, .done=d, .success=s};
        v->d.no_mem=bounded(mem,UINT8_MAX,&v->partial);
        v->d.timeout=bounded(timeout,UINT8_MAX,&v->partial);
        if (r>m->peak_retry) { m->peak_retry=r; m->peak_ms=elapsed; }
    }
    for (unsigned j=0;j<CL_CLIPS;j++) {
        clip_t *c=&m->clips[j];
        if (c->kind && !c->closed && at-c->at<=CL_POST_MS)
            accumulate(&c->tx,v,at==c->at);
    }
    // Heuristic markers, NOT a verdict on video. No RF changes or I/O here.
    if (m->count<2 || !m->session.two || at-m->session.two<3000U) return;
    unsigned category, value;
    const char *reason;
    if (v->mask && (mem || timeout)) {
        category=0; reason="txerr"; value=mem+timeout;
    } else if (v->kib<24) {
        category=1; reason="heap"; value=v->kib;
    } else if (v->mask && elapsed>=250 && elapsed<=750 && r>=64 &&
               r*1000U>=elapsed*192U && r*3U>=s) {
        // Absolute retry spike with nontrivial activity relative to success.
        // Counters are not interchangeable and this is not a packet-loss ratio.
        category=2; reason="retry"; value=r;
    } else return;
    if ((m->last_trigger[category] && at-m->last_trigger[category]<60000U) ||
        (m->last_trigger_any && at-m->last_trigger_any<20000U)) return;
    m->last_trigger[category]=m->last_trigger_any=at;
    clip(m,at,reason,0,value,false);
}

static void add_station(metrics_t *m, uint32_t at, const uint8_t *mac, bool inferred)
{
    if (find(m, mac)) return;
    for (unsigned i = 0; i < CL_CLIENTS; ++i) {
        client_t *s = &m->stations[i];
        if (s->id) continue;
        s->id = ++m->ever;
        s->join = at;
        memcpy(s->mac, mac, 6);
        if (inferred) ++m->syncs;
        note(m, at, inferred ? "seen" : "join", s->id, 0);
        if (++m->count >= 2 && !m->session.two) m->session.two = at;
        return;
    }
    if (!inferred) note(m, at, "full", 0, 0);
}
void joined(metrics_t *m, uint32_t at, const uint8_t *mac)
{
    add_station(m, at, mac, false);
}
void leased(metrics_t *m, uint32_t at, const uint8_t *mac, const char *ip)
{
    client_t *s = find(m, mac);
    if (!s) { note(m, at, "lease", 0, 0); return; }
    if (!ip || !ip[0] || strlen(ip) >= sizeof(s->ip) ||
        strspn(ip, "0123456789.") != strlen(ip)) return;
    if (!s->lease) {
        s->lease = at;
        if (++m->assigned >= 2 && !m->session.paired) m->session.paired = at;
    }
    if (strcmp(s->ip, ip)) note(m, at, "lease", s->id, at - s->join);
    strcpy(s->ip, ip);
}
static void clear_station(metrics_t *m, client_t *s)
{
    if (s->lease) --m->assigned;
    memset(s, 0, sizeof(*s));
    --m->count;
}
void left(metrics_t *m, uint32_t at, const uint8_t *mac, uint32_t reason)
{
    client_t *s = find(m, mac);
    note(m, at, "leave", s ? s->id : 0, reason);
    if (!s) return;
    clip(m, at, "leave", s->id, reason, false);
    clear_station(m, s);
    ++m->session.drops;
}
void stopped(metrics_t *m, uint32_t at)
{
    memset(m->stations, 0, sizeof(m->stations));
    m->count = m->assigned = m->prev_count = 0;
    note(m, at, "stop", 0, 0);
}

// Hardware counter semantics are SDK-specific. Only accept small deltas;
// a large backward step not near wrap is more likely a counter reset.
static bool rx_diff(uint16_t old, uint16_t now, uint16_t *delta)
{
    *delta=(uint16_t)(now-old);
    return *delta<=32767U && (now>=old || (old>=0xc000U && now<0x4000U));
}
void record_link(metrics_t *m, uint32_t at, radio_rx_t rx, uint64_t wall_us, uint64_t idle_us)
{
    link_diag_t *l=&m->link;
    uint32_t elapsed=at-l->at;
    if (l->started && !elapsed) return;
    bool span=l->started && elapsed>=100U && elapsed<=CL_PERIOD+250U;
    link_bin_t b={.at=at,.ms=elapsed<=UINT16_MAX?(uint16_t)elapsed:0,
                  .idle=UINT16_MAX,.peers=(uint8_t)m->count};
    if (span && l->wall_us && wall_us>l->wall_us && idle_us>=l->idle_us) {
        uint64_t dt=wall_us-l->wall_us, di=idle_us-l->idle_us;
        if (dt<=2300000 && di<=dt+2000)
            b.idle=di>=dt?1000:(uint16_t)((di*1000+dt/2)/dt);
    }
    if (span && l->peers==2 && m->count==2 && l->ever==m->ever) {
        b.flags|=4;
        if (b.idle<=1000 && elapsed>=250 && elapsed<=750) {
            if (!l->dual_windows || b.idle<l->dual_min) {
                l->dual_min=b.idle; l->dual_low_at=at;
            }
            ++l->dual_windows;
            if (b.idle<50) ++l->dual_busy_windows;
        }
    }
    l->rx_valid=span && rx.valid && l->prev.valid &&
        rx_diff(l->prev.full,rx.full,&b.full) && rx_diff(l->prev.fifo,rx.fifo,&b.fifo) &&
        rx_diff(l->prev.fcs,rx.fcs,&b.fcs);
    if (l->rx_valid) {
        b.flags|=1; ++l->windows; l->full+=b.full; l->fifo+=b.fifo; l->fcs+=b.fcs;
    } else if (l->started) {
        ++l->gaps;
        b.full=b.fifo=b.fcs=0;
    }
    if (span && m->interval_count) {
        const interval_t *v=&m->intervals[(m->interval_next+CL_FAST_RING-1)%CL_FAST_RING];
        if (v->at==at && v->d.ms==elapsed && v->mask && !v->partial) {
            b.flags|=2; b.retry=v->d.retry; b.success=v->d.success;
        }
    }
    if (l->started) {
        l->recent[l->next]=b;
        l->next=(l->next+1)%CL_FAST_RING;
        if (l->count<CL_FAST_RING) ++l->count;
        if (l->mark_active) {
            if (at-l->mark_at<=CL_POST_MS && l->marked<CL_MARK_SAMPLES) l->mark[l->marked++]=b;
            else l->mark_active=false;
        }
    }
    l->started=true; l->at=at; l->prev=rx; l->peers=b.peers; l->ever=m->ever;
    l->wall_us=wall_us; l->idle_us=idle_us;
}

bool mark_event(metrics_t *m, uint32_t at)
{
    if (m->session.markers && (uint32_t)(at - m->last_mark) < 1500U) return false;
    m->last_mark = at;
    link_diag_t *l=&m->link;
    l->mark_at=at; l->marked=0; l->mark_active=true;
    for (unsigned i=0;i<l->count;i++) {
        const link_bin_t *b=&l->recent[(l->next+CL_FAST_RING-l->count+i)%CL_FAST_RING];
        if (at-b->at<CL_PRE_MS) l->mark[l->marked++]=*b;
    }
    note(m, at, "mark", 0, ++m->session.markers);
    clip(m, at, "mark", 0, m->session.markers, true);
    return true;
}

// An out-of-order or missed driver event must not leave a stale device forever.
// Only reconcile consecutive, successful driver snapshots. Never invent DHCP
// leases or disconnect codes; inferences are labeled separately.
static void reconcile(metrics_t *m, uint32_t at, const reading_t *list, int count)
{
    for (unsigned i = 0; i < CL_CLIENTS; ++i) {
        client_t *s = &m->stations[i];
        if (!s->id) continue;
        bool present = false;
        for (int j = 0; j < count; ++j)
            if (!memcmp(list[j].mac, s->mac, 6)) { present = true; break; }
        if (present || count < 0) s->misses = 0;
        else if (++s->misses >= 3) {
            note(m, at, "absent", s->id, s->misses);
            clip(m, at, "absent", s->id, s->misses, false);
            ++m->syncs;
            clear_station(m, s);
        }
    }
    for (int j = 0; j < count; ++j) {
        if (find(m, list[j].mac)) continue;
        for (unsigned k = 0; k < m->prev_count; ++k) {
            if (!memcmp(list[j].mac, m->prev_macs[k], 6)) {
                add_station(m, at, list[j].mac, true);
                break;
            }
        }
    }
    m->prev_count = 0;
    for (int j = 0; j < count; ++j) memcpy(m->prev_macs[m->prev_count++], list[j].mac, 6);
}

void record_sample(metrics_t *m, uint32_t at, const reading_t *list, int count,
                   unsigned heap, unsigned low, unsigned largest, unsigned lag)
{
    if (count > CL_CLIENTS || (count > 0 && !list)) count = -1;
    reconcile(m, at, list, count);
    point_t *p = &m->points[m->points_total++ % CL_POINTS];
    memset(p, 0, sizeof(*p));
    p->at = at;
    p->heap_kib = heap / 1024U;
    p->lag = lag > UINT16_MAX ? UINT16_MAX : (uint16_t)lag;
    p->measured = count >= 0;
    m->free_heap = heap;
    m->largest = largest;
    m->session.min_heap = low;
    if (count < 0) ++m->read_errors;
    if (lag > m->max_lag) m->max_lag = lag;
    if (lag > 100) ++m->late_samples;
    unsigned capture = 0;
    for (unsigned i = 0; i < CL_CLIENTS; ++i) {
        client_t *s = &m->stations[i];
        if (!s->id) continue;
        int previous = s->rssi;
        s->rssi = 0;
        for (int j = 0; j < count; ++j) {
            if (memcmp(list[j].mac, s->mac, 6)) continue;
            int rssi = list[j].rssi;
            if (rssi < 0 && rssi >= -127) s->rssi = (int8_t)rssi;
            s->phy = list[j].phy;
            if (list[j].width_checked) s->width = list[j].width;
            break;
        }
        p->ids[i] = s->id;
        p->dbm[i] = s->rssi;
        // Hysteresis and per-station cooldown. No inference about video delivery.
        if (s->rssi && s->rssi >= -65) s->weak_latched = false;
        if (s->rssi <= -72) {
            if (s->weak_count < 2) ++s->weak_count;
            if (!s->weak_latched && (s->weak_count >= 2 ||
                (previous && previous - s->rssi >= 14)) &&
                (!s->weak_at || (uint32_t)(at - s->weak_at) >= 30000U)) {
                s->weak_at = at;
                s->weak_latched = true;
                capture |= 1U << i;
            }
        } else s->weak_count = 0;
    }
    advance_clips(m, p);
    for (unsigned i = 0; i < CL_CLIENTS; ++i) {
        if (capture & (1U << i)) clip(m, at, "weak", p->ids[i], (uint32_t)(-p->dbm[i]), false);
    }
    if (lag > 100 && (!m->last_lag_clip || (uint32_t)(at - m->last_lag_clip) >= 30000U)) {
        m->last_lag_clip = at;
        clip(m, at, "late", 0, lag, false);
    }
}
