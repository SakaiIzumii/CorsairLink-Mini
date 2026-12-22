#include "model.h"
#include "journal.h"
#include <stdarg.h>
#include <stdio.h>
#include <string.h>

typedef struct {
    emit_fn emit;
    void *arg;
    size_t used;
    char block[1024];
} writer_t;

static bool flush(writer_t *w)
{
    if (w->used && !w->emit(w->arg, w->block, w->used)) return false;
    w->used = 0;
    return true;
}

static bool put(writer_t *, const char *, ...) __attribute__((format(printf, 2, 3)));
static bool put(writer_t *w, const char *fmt, ...)
{
    for (int attempt = 0; attempt < 2; ++attempt) {
        size_t left = sizeof(w->block) - w->used;
        va_list ap;
        va_start(ap, fmt);
        int n = vsnprintf(w->block + w->used, left, fmt, ap);
        va_end(ap);
        if (n < 0) return false;
        if ((size_t)n < left) {
            w->used += (size_t)n;
            return true;
        }
        if (!flush(w)) return false;
    }
    return false;
}

#define W(...) do { if (!put(&w, __VA_ARGS__)) return false; } while (0)
#define U(v) ((unsigned)(v))
#define BOOL(v) ((v) ? "true" : "false")
static bool write_span(writer_t *w, const char *name, const tx_span_t *s)
{
    return put(w,"\"%s\":{\"ms\":%u,\"retry\":%u,\"done\":%u,\"success\":%u,\"noMem\":%u,\"timeout\":%u}",
               name,U(s->ms),U(s->retry),U(s->done),U(s->success),U(s->no_mem),U(s->timeout));
}
static bool write_evidence(writer_t *w,const evidence_t *e,bool complete)
{
    if (!put(w,",\"tx\":{") || !write_span(w,"pre",&e->pre) || !put(w,",") ||
        !write_span(w,"post",&e->post) ||
        !put(w,",\"mask\":%u,\"peakRetry\":%u,\"peakMs\":%u,\"partial\":%s,\"minHeapKiB\":",
             U(e->mask),U(e->peak_retry),U(e->peak_ms),BOOL(e->partial || !complete))) return false;
    if (e->min_kib==UINT16_MAX) {
        if (!put(w,"null")) return false;
    } else if (!put(w,"%u",U(e->min_kib))) return false;
    if (!put(w,",\"peers\":[")) return false;
    unsigned n=0;
    for (unsigned i=0;i<2;i++) {
        if (e->ids[i] && !put(w,"%s[%u,%d]",n++?",":"",U(e->ids[i]),(int)e->weak[i])) return false;
    }
    return put(w,"]}");
}
static bool write_queue(writer_t *out,const queue_bin_t *q,bool known)
{
    if (!known) return put(out,"null");
    if (!put(out,"{\"retry\":%u,\"success\":%u,\"ack\":%u,\"ba\":%u,\"collision\":%u,"
                 "\"waitAck\":%u,\"waitCts\":%u,\"seqMaxRaw\":%u,\"meanUs\":",
                 U(q->retry),U(q->success),U(q->ack),U(q->ba),U(q->collision),
                 U(q->wait_ack),U(q->wait_cts),U(q->seq_max_raw))) return false;
    return q->mean_us==UINT16_MAX ? put(out,"null}") : put(out,"%u}",U(q->mean_us));
}
static bool write_perf(writer_t *out,const perf_t *p)
{
    if (!put(out,",\"radioPeak\":")) return false;
    if (!p->mask) {
        if (!put(out,"null")) return false;
    } else if (!put(out,"{\"at\":%u,\"ms\":%u,\"mask\":%u,\"clipped\":%s,\"be\":",
                   U(p->at),U(p->ms),U(p->mask),BOOL(p->clipped)) ||
               !write_queue(out,&p->be,p->mask&4) || !put(out,",\"vi\":") ||
               !write_queue(out,&p->vi,p->mask&2) || !put(out,"}")) return false;
    if (!put(out,",\"monitor\":{\"sampleMaxMs\":%u,\"skipped\":%u,\"flashMaxMs\":",
             U(p->sample_max_ms),U(p->skipped))) return false;
    if (p->flash_known) {
        if (!put(out,"%u,\"flashMaxAt\":%u",U(p->flash_max_ms),U(p->flash_at))) return false;
    } else if (!put(out,"null,\"flashMaxAt\":null")) return false;
    if (!put(out,",\"lastProtocols\":%u,\"lastDualPhy\":[",U(p->protocols))) return false;
    for (unsigned j=0,n=0;j<2;j++) if (p->ids[j] &&
        !put(out,"%s[%u,%u]",n++?",":"",U(p->ids[j]),U(p->phy[j]))) return false;
    return put(out,"]}");
}
static bool write_history(writer_t *out,const struct journal *h,bool details)
{
    if (!h) return true;
#define H(...) do { if (!put(out,__VA_ARGS__)) return false; } while (0)
    H(",\"flash\":{\"format\":1,\"limit\":%u,\"current\":%u,\"writes\":%u,\"failures\":%u,"
      "\"skipped\":%u,\"lastWriteMs\":%u,\"maxWriteMs\":%u,\"error\":%u,\"paused\":%s,\"waiting\":%s},\"history\":[",
      U(TRIPS),U(h->current),U(h->writes),U(h->failures),U(h->skipped),U(h->last_ms),
      U(h->max_ms),U(h->error),BOOL(h->paused),BOOL(h->waiting));
    for (unsigned i=0;i<h->count;i++) {
        const trip_t *t=h->list+i;
        bool closed=false;
        uint32_t marked=0;
        for (unsigned j=0;j<t->clips;j++) {
            const log_clip_t *c=t->clip+j;
            if (t->markers && c->value==t->markers && !strcmp(journal_name(c->kind),"mark")) {
                closed=c->complete; marked=c->at;
            }
        }
        H("%s{\"trip\":%u,\"serial\":%u,\"boot\":%u,\"up\":%u,\"channel\":%u,"
          "\"profile\":\"%s\",\"reset\":\"%s\",\"drops\":%u,\"markers\":%u,\"markAt\":%u,"
          "\"markComplete\":%s,\"auto\":%u,\"maxLag\":%u,\"minHeap\":%u,\"paired\":%u",
          i?",":"",U(t->trip),U(t->serial),U(t->boot),U(t->up),U(t->channel),
          tuning[t->profile].name,journal_reset(t->reason),U(t->drops),U(t->markers),
          U(marked),BOOL(closed),U(t->automatic),U(t->max_lag),U(t->min_heap),U(t->paired));
        H(",\"legacy\":%s,\"ht40\":%s,\"ac\":%s",BOOL(t->flags&1),BOOL(t->flags&8),BOOL(t->flags&16));
        tx_log_t x={0};
        bool evidence=t->reserved==EVIDENCE_TAG;
        bool snapshot=(evidence || t->reserved==TX_LOG_TAG) && t->points<=TX_LOG_START;
        if (snapshot)
            memcpy(&x,(const uint8_t *)t+offsetof(trip_t,point)+TX_LOG_START*sizeof(log_point_t),
                   evidence?sizeof(x):offsetof(tx_log_t,observed));
        if (evidence) {
            H(",\"actualChannel\":%u,\"width\":%u,\"secondary\":%u,\"rawSide\":%u,"
              "\"peakRetry\":%u,\"peakMs\":%u",U(x.observed.primary),U(x.observed.width),
              U(x.observed.secondary),U(x.observed.side),U(x.peak_retry),U(x.peak_ms));
        }
        if (details) {
            perf_t perf;
            if (restore_perf(t,&perf) && !write_perf(out,&perf)) return false;
            H(",\"ap\":%u,\"dhcp\":%u,\"two\":%u,\"gateway\":%s,\"safe\":%s,"
              "\"late\":%u,\"readErrors\":%u,\"syncs\":%u,\"eventsTotal\":%u,\"events\":[",
              U(t->ap),U(t->dhcp),U(t->two),BOOL(!(t->flags&2)),BOOL(t->flags&4),
              U(t->late),U(t->errors),U(t->syncs),U(t->nevents));
            for (unsigned j=0;j<t->events;j++) {
                const log_event_t *e=t->event+j;
                H("%s[%u,\"%s\",%u,%u]",j?",":"",U(e->at),journal_name(e->kind),U(e->id),U(e->value));
            }
            H("],\"clips\":[");
            for (unsigned j=0;j<t->clips;j++) {
                const log_clip_t *c=t->clip+j;
                H("%s{\"at\":%u,\"why\":\"%s\",\"id\":%u,\"value\":%u,\"before\":%u,"
                  "\"after\":%u,\"errors\":%u,\"peer\":%u,\"weak\":%d,\"heap\":%u,\"late\":%u,\"complete\":%s",
                  j?",":"",U(c->at),journal_name(c->kind),U(c->id),U(c->value),U(c->before),U(c->after),
                  U(c->errors),U(c->peer),(int)c->weak,U(c->heap),U(c->lag),BOOL(c->complete));
                if (evidence) {
                    evidence_t saved;
                    memcpy(&saved,(const uint8_t *)t+evidence_offset(j),sizeof(saved));
                    if (!write_evidence(out,&saved,c->complete)) return false;
                }
                H("}");
            }
            H("]");
            if (snapshot) {
                H(",\"txStats\":{\"at\":%u,\"valid\":%s,\"mask\":%u,\"retry\":%u,"
                  "\"done\":%u,\"success\":%u,\"noMem\":%u,\"timeout\":%u,"
                  "\"bootQdbm\":%d,\"limitQdbm\":%d}",
                  U(x.at),BOOL(x.valid),U(x.mask),U(x.retry),U(x.done),
                  U(x.success),U(x.no_mem),U(x.timeout),x.before,x.limit);
            }
            H(",\"tail\":[");
            for (unsigned j=0;j<t->points;j++) {
                const log_point_t *p=t->point+j;
                H("%s[%u,%u,%u,%u,%u,%d]",j?",":"",U(p->at),U(p->heap),U(p->lag),
                    U(p->valid),U(p->clients),(int)p->weakest);
            }
            H("]");
        }
        H("}");
    }
    H("]");
#undef H
    return true;
}
static bool write_link_bin(writer_t *out,const link_bin_t *b,unsigned i)
{
    if (!put(out,"%s[%u,%u,%u,%u,",i?",":"",U(b->at),U(b->ms),U(b->peers),U(b->flags))) return false;
    if (b->idle<=1000) {
        if (!put(out,"%u,",U(b->idle))) return false;
    } else if (!put(out,"null,")) return false;
    if (b->flags&1) {
        if (!put(out,"%u,%u,%u,",U(b->full),U(b->fifo),U(b->fcs))) return false;
    } else if (!put(out,"null,null,null,")) return false;
    return b->flags&2?put(out,"%u,%u]",U(b->retry),U(b->success)):put(out,"null,null]");
}
static bool write_link(writer_t *out,const link_diag_t *l,bool shared)
{
    const link_bin_t *last=l->count?&l->recent[(l->next+CL_FAST_RING-1)%CL_FAST_RING]:NULL;
    if (!put(out,",\"linkDiag\":{\"at\":%u,\"cpuHz\":%u,\"idlePermille\":",U(l->at),U(l->cpu_hz))) return false;
    if (last && last->idle<=1000) {
        if (!put(out,"%u",U(last->idle))) return false;
    } else if (!put(out,"null")) return false;
    if (!put(out,",\"dualMinIdlePermille\":")) return false;
    if (l->dual_windows) {
        if (!put(out,"%u",U(l->dual_min))) return false;
    } else if (!put(out,"null")) return false;
    if (!put(out,",\"dualLowAt\":%u,\"dualWindows\":%u,\"dualBelow5Pct\":%u,"
                 "\"dualWidthAt\":%u,\"lastDualWidth\":[%u,%u],"
                 "\"rxValid\":%s,\"windows\":%u,\"gaps\":%u,\"full\":%u,\"fifo\":%u,\"fcs\":%u",
             U(l->dual_low_at),U(l->dual_windows),U(l->dual_busy_windows),U(l->dual_width_at),
             U(l->dual_width[0]),U(l->dual_width[1]),BOOL(l->rx_valid),U(l->windows),
             U(l->gaps),U(l->full),U(l->fifo),U(l->fcs))) return false;
    if (shared) {
        if (l->prev.valid && !put(out,",\"rawFullFifoFcs\":[%u,%u,%u]",
                                  U(l->prev.full),U(l->prev.fifo),U(l->prev.fcs))) return false;
        if (!put(out,",\"fields\":[\"at\",\"ms\",\"stations\",\"flags\",\"idlePermille\","
                     "\"full\",\"fifo\",\"fcs\",\"retry\",\"success\"],\"samples\":[")) return false;
        for (unsigned i=0;i<l->count;i++)
            if (!write_link_bin(out,&l->recent[(l->next+CL_FAST_RING-l->count+i)%CL_FAST_RING],i)) return false;
        if (!put(out,"],\"markAt\":%u,\"markSamples\":[",U(l->mark_at))) return false;
        for (unsigned i=0;i<l->marked;i++) if (!write_link_bin(out,&l->mark[i],i)) return false;
        if (!put(out,"]")) return false;
    }
    return put(out,"}");
}
bool serialize_view(const view_t *v, bool shared, emit_fn fn, void *arg)
{
    // No raw network configuration, headers, hostname or MAC ever leaves this function.
    writer_t w = {.emit=fn, .arg=arg};
    const metrics_t *m = v->data;
    const session_t *s = &m->session;
    if (s->profile >= PROFILE_COUNT) return false;
    const tuning_t *t = &tuning[s->profile];
    W("{\"schema\":3,\"kind\":\"corsairlink-ap\",\"simulation\":false,\"shared\":%s,"
      "\"version\":\"%s\",\"boot\":%u,\"reset\":\"%s\",\"slot\":\"%s\",\"up\":%u,",
      BOOL(shared), v->version, U(s->boot), v->reset, v->slot, U(v->now));
    W("\"lab\":%u,\"labId\":\"%s\",", U(v->lab), v->lab_id ? v->lab_id : "");
    W("\"rawSide\":%u,\"radioReason\":\"%s\",",v->raw_side,v->radio_reason ? v->radio_reason : "unavailable");
    if (!shared) W("\"ssid\":\"%s\",", v->local_ssid);
    if (m->tx_count) {
        const tx_point_t *latest=&m->tx_points[(m->tx_next+CL_TX_RING-1)%CL_TX_RING];
        const radio_stats_t *x=&latest->tx;
        W("\"txStats\":{\"at\":%u,\"valid\":%s,\"mask\":%u,\"retry\":%u,"
          "\"done\":%u,\"success\":%u,\"noMem\":%u,\"timeout\":%u,"
          "\"bootQdbm\":%d,\"limitQdbm\":%d",
          U(latest->at),BOOL(x->valid),U(x->ac_mask),U(x->retry),U(x->done),
          U(x->success),U(x->no_mem),U(x->timeout),m->tx_before,m->tx_limit);
        if (shared) {
            W(",\"fields\":[\"at\",\"valid\",\"mask\",\"retry\",\"done\",\"success\",\"noMem\",\"timeout\"],\"samples\":[");
            for (unsigned i=0;i<m->tx_count;i++) {
                const tx_point_t *p=&m->tx_points[(m->tx_next+CL_TX_RING-m->tx_count+i)%CL_TX_RING];
                x=&p->tx;
                W("%s[%u,%s,%u,%u,%u,%u,%u,%u]",i?",":"",U(p->at),BOOL(x->valid),
                  U(x->ac_mask),U(x->retry),U(x->done),U(x->success),U(x->no_mem),U(x->timeout));
            }
            W("]");
        }
        W("},");
    }
    W("\"ht40\":%s,\"ac\":%s,\"secondary\":%u,", BOOL(v->ht40),BOOL(v->ac),v->secondary);
    W("\"channel\":%u,\"five\":%s,\"width\":%u,\"protocols\":%u,\"legacy\":%s,"
      "\"gateway\":%s,\"safe\":%s,\"profile\":\"%s\","
      "\"buffers\":{\"staticRx\":%u,\"dynamicRx\":%u,\"dynamicTx\":%u,\"rxBA\":%u},",
      v->channel, BOOL(v->five), v->width, v->protocols, BOOL(v->legacy),
      BOOL(v->gateway), BOOL(m->safe), t->name, U(t->rx_static), U(t->rx_dynamic),
      U(t->tx_dynamic), U(t->rx_ba));
    W("\"ap\":%u,\"dhcp\":%u,\"serving\":%s,\"two\":%u,\"paired\":%u,\"drops\":%u,"
      "\"markers\":%u,\"minHeap\":%u,\"heap\":%u,\"largest\":%u,\"maxLag\":%u,"
      "\"late\":%u,\"readErrors\":%u,\"period\":%u,\"trial\":%u,\"update\":%u,"
      "\"canUpdate\":%s,\"stations\":[",
      U(s->ap), U(s->dhcp), BOOL(v->serving), U(s->two), U(s->paired), U(s->drops),
      U(s->markers), U(s->min_heap), U(m->free_heap), U(m->largest), U(m->max_lag),
      U(m->late_samples), U(m->read_errors), CL_PERIOD, v->trial, v->update, BOOL(v->ready_to_update));
    unsigned count = 0;
    for (unsigned i = 0; i < CL_CLIENTS; i++) {
        const client_t *c = &m->stations[i];
        if (!c->id) continue;
        W("%s{\"id\":%u,\"join\":%u,\"lease\":%u,\"rssi\":%d,\"phy\":%u",
          count++ ? "," : "", U(c->id), U(c->join), U(c->lease), (int)c->rssi, U(c->phy));
        W(",\"width\":%u",U(c->width));
        if (!shared) W(",\"ip\":\"%s\"", c->ip);
        W("}");
    }
    W("],\"events\":[");
    uint32_t first = m->events_total > CL_EVENTS ? m->events_total - CL_EVENTS : 0;
    for (uint32_t i = first; i < m->events_total; ++i) {
        const event_t *e = &m->events[i % CL_EVENTS];
        W("%s[%u,\"%s\",%u,%u]", i == first ? "" : ",", U(e->at), e->name, U(e->id), U(e->value));
    }
    W("],\"points\":[");
    first = m->points_total > CL_POINTS ? m->points_total - CL_POINTS : 0;
    for (uint32_t i = first; i < m->points_total; ++i) {
        const point_t *p = &m->points[i % CL_POINTS];
        W("%s[%u,%u,%u,%u", i == first ? "" : ",", U(p->at), U(p->heap_kib), U(p->lag), U(p->measured));
        for (unsigned j = 0; j < CL_CLIENTS; ++j) {
            if (p->ids[j]) W(",%u,%d", U(p->ids[j]), (int)p->dbm[j]);
        }
        W("]");
    }
    W("],\"syncs\":%u,\"capture\":{\"pre\":%u,\"post\":%u,\"auto\":%u},\"clips\":[",
      U(m->syncs), CL_PRE_MS, CL_POST_MS, U(m->auto_total));
    count = 0;
    for (unsigned i = 0; i < CL_CLIPS; ++i) {
        const clip_t *c = &m->clips[i];
        if (!c->kind) continue;
        W("%s{\"at\":%u,\"why\":\"%s\",\"id\":%u,\"value\":%u,\"before\":%u,"
          "\"after\":%u,\"errors\":%u,\"peer\":%u,\"weak\":%d,\"heap\":%u,\"late\":%u,\"complete\":%s",
          count++ ? "," : "", U(c->at), c->kind, U(c->id), U(c->value), U(c->before),
          U(c->after), U(c->missed), U(c->weakest_id), (int)c->weakest_dbm,
          U(c->lowest_heap), U(c->worst_lag), BOOL(c->closed));
        if (!write_evidence(&w,&c->tx,c->closed)) return false;
        W("}");
    }
    W("],\"previous\":[");
    count = 0;
    for (unsigned i = 0; i < CL_PREVIOUS; ++i) {
        const session_t *old = v->previous + i;
        if (!old->boot || old->profile >= PROFILE_COUNT) continue;
        W("%s{\"boot\":%u,\"up\":%u,\"ap\":%u,\"dhcp\":%u,\"two\":%u,\"paired\":%u,"
          "\"drops\":%u,\"markers\":%u,\"minHeap\":%u,\"channel\":%u,\"profile\":\"%s\"}",
          count++ ? "," : "", U(old->boot), U(old->uptime), U(old->ap), U(old->dhcp),
          U(old->two), U(old->paired), U(old->drops), U(old->markers), U(old->min_heap),
          U(old->channel), tuning[old->profile].name);
    }
    W("]");
    const char *power = !m->tx_before || !m->tx_limit ? "read-failed" :
        m->tx_rejected ? "rejected" : !m->tx_request ? "unchanged" :
        m->tx_request==m->tx_limit ? "applied" : "limited";
    W(",\"performance\":{\"psram\":%s,\"bufferBytes\":%u,\"requestedQdbm\":%u,"
      "\"txState\":\"%s\",\"dynamicCs\":\"%s\",\"deferred\":%u,\"liveQdbm\":%u,\"liveAt\":%u",
      BOOL(v->external_scratch),U(v->scratch_bytes),U(m->tx_request),power,
      !m->cs_requested ? "default" : m->cs_accepted ? "accepted" : "rejected",
      v->history ? U(v->history->deferred) : 0U,U(m->tx_live),U(m->live_at));
    W("}");
    if (!write_link(&w,&m->link,shared)) return false;
    if (!write_perf(&w,&m->perf)) return false;
    if (!write_history(&w,v->history,shared)) return false;
    W("}");
    return flush(&w);
}
