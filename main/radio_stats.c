#include "radio_stats.h"
#include "sdkconfig.h"

#if CONFIG_ESP_WIFI_ENABLE_WIFI_TX_STATS && CONFIG_SOC_WIFI_HE_SUPPORT
#include "esp_wifi.h"
#include "esp_wifi_he.h"
#include "esp_private/esp_wifi_he_private.h"

// The read interface is private to the pinned ESP-IDF. Use the full failure
// array required by its itwt example, once in BSS rather than on task stack.
static esp_test_tx_fail_statistics_t failures[TEST_TX_FAIL_MAX];
static const esp_wifi_aci_t categories[] = { ESP_WIFI_ACI_BE, ESP_WIFI_ACI_VI };
static uint8_t enabled;
static radio_detail_t radio_cache;  // owned exclusively by the monitor
_Static_assert(ESP_WIFI_ACI_BE == 2 && ESP_WIFI_ACI_VI == 1, "changed ACI mask layout");

radio_detail_t radio_detail_read_cached(void)
{
    return radio_cache;
}

void radio_stats_start(void)
{
    enabled = 0;
    radio_cache = (radio_detail_t){0};
    // Prefer BE under memory pressure. A missing counter is not an AP error.
    for (unsigned i = 0; i < sizeof categories / sizeof categories[0]; ++i) {
        const esp_wifi_aci_t ac = categories[i];
        if (esp_wifi_enable_tx_statistics(ac, true) == ESP_OK)
            enabled |= (uint8_t)(1u << ac);
    }
}

radio_stats_t radio_stats_read(void)
{
    radio_stats_t sample = { .ac_mask = enabled };
    // Preserve modulo-2^32 driver counters: never clear, accumulate previous
    // snapshots, or claim partial queue reads are a valid combined snapshot.
    for (unsigned i = 0; i < sizeof categories / sizeof categories[0]; ++i) {
        const esp_wifi_aci_t ac = categories[i];
        if (!(enabled & (1u << ac))) continue;
        esp_test_tx_statistics_t tx = {0};
        // Reuse the large driver scratch array. Do not let a missing failure
        // count inherit the preceding queue's value.
        failures[TEST_TX_WAIT_ACK].count = 0;
        failures[TEST_TX_WAIT_CTS].count = 0;
        if (esp_wifi_get_tx_statistics(ac, &tx, failures) != ESP_OK) {
            radio_cache = (radio_detail_t){0};
            return (radio_stats_t){ .ac_mask = enabled };
        }
        // IDF v6.1.1 examples/wifi/itwt/main/wifi_stats_cmd.c:172-224.
        radio_ac_t *q = ac == ESP_WIFI_ACI_BE ? &radio_cache.be : &radio_cache.vi;
        *q = (radio_ac_t){
            .retry = tx.retry_edca + tx.retry_tb, .success = tx.tx_succ,
            .ack = tx.rx_ack, .ba = tx.rx_ba, .collision = tx.collision,
            .wait_ack = failures[TEST_TX_WAIT_ACK].count,
            .wait_cts = failures[TEST_TX_WAIT_CTS].count,
            .seq_max = tx.tx_seq_max_rtt, .total_rtt = tx.tx_tot_rtt,
            .attempts = tx.tb_times + (tx.tx_enable - tx.tb_last)
        };
        sample.retry += q->retry;
        sample.done += tx.tx_complete;
        sample.success += tx.tx_succ;
        sample.no_mem += tx.tx_no_mem;
        sample.timeout += tx.timeout;
    }
    radio_cache.mask = enabled;
    sample.valid = enabled != 0;
    return sample;
}
#else
radio_detail_t radio_detail_read_cached(void) { return (radio_detail_t){0}; }
void radio_stats_start(void) {}
radio_stats_t radio_stats_read(void) { return (radio_stats_t){0}; }
#endif

#if CONFIG_ESP_WIFI_ENABLE_WIFI_RX_STATS && CONFIG_SOC_WIFI_HE_SUPPORT
#include "esp_wifi.h"
#include "esp_wifi_he.h"
#include "esp_private/esp_wifi_he_private.h"
static bool rx_enabled;
void radio_rx_start(void)
{
    // No MU counters, packet capture, direct register reads or counter clears.
    rx_enabled = esp_wifi_enable_rx_statistics(true, false) == ESP_OK;
}
radio_rx_t radio_rx_read(void)
{
    esp_test_hw_rx_statistics_t r = {0};
    if (!rx_enabled || esp_test_get_hw_rx_statistics(&r) != ESP_OK) return (radio_rx_t){0};
    return (radio_rx_t){.valid=true, .full=r.rx_buf_fullcnt,
                       .fifo=r.rx_fifo_ovfcnt, .fcs=r.rx_fcs_err};
}
#else
void radio_rx_start(void) {}
radio_rx_t radio_rx_read(void) { return (radio_rx_t){0}; }
#endif
