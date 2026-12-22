#pragma once
#include <stdbool.h>
#include <stdint.h>

// Raw 16-bit hardware telemetry. Aggregate across the radio, not a peer.
typedef struct { uint16_t full, fifo, fcs; bool valid; } radio_rx_t;
void radio_rx_start(void);
radio_rx_t radio_rx_read(void);

// Raw driver TX counters, not client-level frame or loss counts. When valid,
// ac_mask bit 2 = BE, bit 1 = VI. Compare only same-boot, same-mask samples.
typedef struct {
    bool valid;
    uint8_t ac_mask;
    uint32_t retry, done, success, no_mem, timeout;
} radio_stats_t;

// Extra raw counters from the *same* SDK calls. BE and VI are access
// categories, not station IDs. Keep this out of radio_stats_t and its rings.
// wait_* count failed responses, not wait times; ack/ba count EDCA responses.
// total_rtt: cumulative hardware TX time (us per IDF itwt); seq_max: raw
// sequence RTT high-water mark including retries, NOT an interval or a delta.
// Neither is end-to-end latency. Compare counters modulo 2^32 on matching
// nonzero masks only. No SDK counters are reset by the collector.
typedef struct {
    uint32_t retry, success, ack, ba, collision, wait_ack, wait_cts, seq_max, total_rtt, attempts;
} radio_ac_t;
typedef struct {
    radio_ac_t be, vi;
    uint8_t mask;  // same bit assignment as ac_mask; zero invalidates both
} radio_detail_t;

// Single owner: call start once after Wi-Fi is up, then read from the AP
// monitor task only. Dashboard clients must use the cached snapshot.
void radio_stats_start(void);
radio_stats_t radio_stats_read(void);
// Monitor task only: read immediately after radio_stats_read(). Returns
// zero before first read, when disabled or after any enabled queue failed.
radio_detail_t radio_detail_read_cached(void);
