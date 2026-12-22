#include <stdio.h>
#include <string.h>
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "esp_attr.h"
#include "esp_check.h"
#include "esp_event.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_random.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "esp_wifi.h"
#include "esp_clk_tree.h"
#include "esp_private/wifi.h"
#include "nvs_flash.h"
#include "cl.h"
#include "journal.h"

#if !CONFIG_IDF_TARGET_ESP32C5 || !CONFIG_SOC_WIFI_SUPPORT_5G || !CONFIG_ESP_WIFI_DYNAMIC_TX_BUFFER
#error "This project needs ESP32-C5 with 5 GHz and dynamic TX buffers."
#endif

static const char *TAG = "corsair";
static unsigned stage;
static void boot_failure(esp_err_t code)
{
    // One address-free diagnostic line. No live traffic logging or UART commands.
    printf("CL3 FAIL %u %u %d\n", (unsigned)(esp_timer_get_time() / 1000), stage, (int)code);
    fflush(stdout);
}
static metrics_t data;
static SemaphoreHandle_t lock;
static bool saving_log;
static RTC_NOINIT_ATTR warm_t warm;
static RTC_NOINIT_ATTR uint32_t rescue;
#define RECOVERY_REQUEST 0x43523321U

uint32_t current_boot(void) { return data.session.boot; }
uint32_t millis_now(void) { return (uint32_t)(esp_timer_get_time() / 1000); }

void snapshot(metrics_t *dst, session_t *previous, struct journal *history)
{
    xSemaphoreTake(lock, portMAX_DELAY);
    *dst = data;
    memcpy(previous, warm.latest + 1, sizeof(session_t) * CL_PREVIOUS);
    journal_copy(history);
    xSemaphoreGive(lock);
}
bool log_pause(bool paused)
{
    // Don't race a journal save already in flight. Never wait for flash
    // while holding the lock also used by the Wi-Fi event task.
    xSemaphoreTake(lock, portMAX_DELAY);
    bool ok = !paused || !saving_log;
    if (ok) journal_pause(paused);
    xSemaphoreGive(lock);
    return ok;
}
bool record_marker(uint32_t *at)
{
    xSemaphoreTake(lock, portMAX_DELAY);
    *at = millis_now();
    bool ok = mark_event(&data, *at);
    if (ok) recorder_sync(&data, &warm, *at);
    xSemaphoreGive(lock);
    return ok;
}

static void event_cb(void *arg, esp_event_base_t base, int32_t ev, void *payload)
{
    if (base == IP_EVENT) {
        ip_event_assigned_ip_to_client_t *e = payload;
        if (!e || ev != IP_EVENT_ASSIGNED_IP_TO_CLIENT || e->esp_netif != arg) return;
    } else if (base != WIFI_EVENT ||
               (ev != WIFI_EVENT_AP_START && ev != WIFI_EVENT_AP_STACONNECTED &&
                ev != WIFI_EVENT_AP_STADISCONNECTED && ev != WIFI_EVENT_AP_STOP)) return;

    xSemaphoreTake(lock, portMAX_DELAY);
    uint32_t at = millis_now();
    if (base == IP_EVENT) {
        ip_event_assigned_ip_to_client_t *e = payload;
        char ip[16] = "";
        if (esp_ip4addr_ntoa(&e->ip, ip, sizeof(ip))) leased(&data, at, e->mac, ip);
    } else if (ev == WIFI_EVENT_AP_START) {
        if (!data.session.ap) data.session.ap = at;
        note(&data, at, "ap", 0, 0);
    } else if (ev == WIFI_EVENT_AP_STACONNECTED) {
        const wifi_event_ap_staconnected_t *e = payload;
        joined(&data, at, e->mac);
    } else if (ev == WIFI_EVENT_AP_STADISCONNECTED) {
        const wifi_event_ap_stadisconnected_t *e = payload;
        left(&data, at, e->mac, e->reason);
    } else {
        stopped(&data, at);
    }
    recorder_sync(&data, &warm, at);
    xSemaphoreGive(lock);
}

static esp_err_t configure_ip(esp_netif_t *net)
{
    esp_netif_ip_info_t addr = {0};
    ESP_RETURN_ON_ERROR(esp_netif_str_to_ip4(CL_HOST, &addr.ip), TAG, "ip");
    addr.gw = addr.ip;
    ESP_RETURN_ON_ERROR(esp_netif_str_to_ip4("255.255.255.0", &addr.netmask), TAG, "mask");
    esp_err_t err = esp_netif_dhcps_stop(net);
    if (err != ESP_OK && err != ESP_ERR_ESP_NETIF_DHCP_ALREADY_STOPPED) return err;
    ESP_RETURN_ON_ERROR(esp_netif_set_ip_info(net, &addr), TAG, "netif");
    if (network.local_only) {
        // IDF DHCP server uses this switch for DHCP option 3. It may still send option 6.
        uint8_t offer_router = 0;
        ESP_RETURN_ON_ERROR(esp_netif_dhcps_option(net, ESP_NETIF_OP_SET,
            ESP_NETIF_ROUTER_SOLICITATION_ADDRESS, &offer_router, sizeof(offer_router)),
            TAG, "DHCP router option");
    }
    return ESP_OK;
}

static esp_err_t radio_options(void)
{
    // C5: 5 GHz HT40 is only legal with 11a/n, not 11ac or 11ax.
    // The SDK chooses the secondary from the primary; never force its sign.
    if (network.legacy) {
        ESP_RETURN_ON_ERROR(esp_wifi_set_protocol(WIFI_IF_AP, WIFI_PROTOCOL_11A | WIFI_PROTOCOL_11N),
                            TAG, "11a/n");
    } else if (network.ac) {
        // AC20 excludes HE while keeping the a/n fallback for older clients.
        ESP_RETURN_ON_ERROR(esp_wifi_set_protocol(WIFI_IF_AP,
            WIFI_PROTOCOL_11A | WIFI_PROTOCOL_11N | WIFI_PROTOCOL_11AC), TAG, "a/n/ac");
    } else {
        // Do not assume the default bitmap when switching from a/n-only mode.
        // A rejected request must not take down a working AP on an OTA boot;
        // expose the actual mask and reason instead of fabricating a match.
        uint8_t all = WIFI_PROTOCOL_11A | WIFI_PROTOCOL_11N | WIFI_PROTOCOL_11AC | WIFI_PROTOCOL_11AX;
        if (esp_wifi_set_protocol(WIFI_IF_AP, all) != ESP_OK)
            ESP_LOGE(TAG, "Mixed protocol request declined; verify driver readback.");
    }
    return esp_wifi_set_bandwidth(WIFI_IF_AP, network.ht40 ? WIFI_BW40 : WIFI_BW20);
}

// Use only the documented post-start API. Keep the PHY tables, board
// calibration, country and automatic rate control intact. 72 and 80 mean
// 18 and 20 dBm API limits, not measured per-packet power or antenna EIRP.
static void radio_tune(void)
{
    const bool sprint = fast_profile(network.profile);
    if (sprint) {
        data.cs_requested = true;
        data.cs_accepted = esp_wifi_set_dynamic_cs(true) == ESP_OK;
    }
    int8_t before = 0, actual = 0;
    if (esp_wifi_get_max_tx_power(&before) != ESP_OK || before < 8 || before > 84) return;
    data.tx_before = before;
    bool request = before >= 80;
    if (sprint && before >= 72 && before < 80) {
        // The country is set to CN/manual before AP start. Do not escalate
        // in an unknown region, or on boards returning a lower power tier.
        wifi_country_t c = {0};
        request = esp_wifi_get_country(&c)==ESP_OK &&
                  !memcmp(c.cc,"CN",2) && c.policy == WIFI_COUNTRY_POLICY_MANUAL &&
                  c.max_tx_power >= 18 && valid_channel(network.channel);
    }
    if (request) {
        data.tx_request = 80;
        data.tx_rejected = esp_wifi_set_max_tx_power(data.tx_request) != ESP_OK;
    }
    if (esp_wifi_get_max_tx_power(&actual) == ESP_OK && actual >= 8 && actual <= 84)
        data.tx_limit = actual;
}

static esp_err_t start_wifi(esp_netif_t *net)
{
    stage = 3;
    ESP_RETURN_ON_ERROR(configure_ip(net), TAG, "interface");
    stage = 4;
    const tuning_t *t = &tuning[network.profile];
    wifi_init_config_t init = WIFI_INIT_CONFIG_DEFAULT();
    init.static_rx_buf_num = t->rx_static;
    init.dynamic_rx_buf_num = t->rx_dynamic;
    init.dynamic_tx_buf_num = t->tx_dynamic;
    init.rx_ba_win = t->rx_ba;
    ESP_RETURN_ON_ERROR(esp_wifi_init(&init), TAG, "init");
    ESP_RETURN_ON_ERROR(esp_event_handler_register(WIFI_EVENT, ESP_EVENT_ANY_ID, event_cb, net), TAG, "event");
    ESP_RETURN_ON_ERROR(esp_event_handler_register(IP_EVENT, IP_EVENT_ASSIGNED_IP_TO_CLIENT, event_cb, net), TAG, "lease event");
    ESP_RETURN_ON_ERROR(esp_wifi_set_storage(WIFI_STORAGE_RAM), TAG, "storage");
    ESP_RETURN_ON_ERROR(esp_wifi_set_mode(WIFI_MODE_AP), TAG, "AP only");
    stage = 5;
    ESP_RETURN_ON_ERROR(esp_wifi_set_country_code("CN", false), TAG, "region");
    wifi_config_t cfg = {.ap = {
        .ssid_len = strlen(network.ssid), .channel = network.channel,
        .max_connection = CL_CLIENTS, .authmode = WIFI_AUTH_WPA2_PSK,
        .pairwise_cipher = WIFI_CIPHER_TYPE_CCMP, .pmf_cfg = {.required = false},
        .beacon_interval = 100, .dtim_period = 1
    }};
    memcpy(cfg.ap.ssid, network.ssid, cfg.ap.ssid_len);
    memcpy(cfg.ap.password, network.password, strlen(network.password));
    // Submit an explicit 5 GHz channel before starting, even on SDKs which
    // require esp_wifi_start() before accepting the single-band setter.
    esp_err_t band = esp_wifi_set_band_mode(WIFI_BAND_MODE_5G_ONLY);
    if (band != ESP_OK && band != ESP_ERR_WIFI_NOT_STARTED) return band;
    ESP_RETURN_ON_ERROR(esp_wifi_set_config(WIFI_IF_AP, &cfg), TAG, "AP config");
    if (band == ESP_OK) ESP_RETURN_ON_ERROR(radio_options(), TAG, "radio options");
    stage = 6;
    ESP_RETURN_ON_ERROR(esp_wifi_start(), TAG, "start");
    if (band == ESP_ERR_WIFI_NOT_STARTED) {
        ESP_RETURN_ON_ERROR(esp_wifi_set_band_mode(WIFI_BAND_MODE_5G_ONLY), TAG, "5 GHz");
        ESP_RETURN_ON_ERROR(radio_options(), TAG, "radio options");
    }
    stage = 7;
    wifi_band_mode_t mode;
    wifi_bandwidth_t width;
    uint8_t ch = 0, proto = 0;
    wifi_second_chan_t secondary;
    ESP_RETURN_ON_ERROR(esp_wifi_get_band_mode(&mode), TAG, "band check");
    ESP_RETURN_ON_ERROR(esp_wifi_get_channel(&ch, &secondary), TAG, "channel check");
    // IDF can select a default primary (e.g. 36) on a band change. Correct
    // it once during startup, and never start a channel switch with users present.
    if (mode == WIFI_BAND_MODE_5G_ONLY && ch != network.channel) {
        wifi_sta_list_t associated = {0};
        ESP_RETURN_ON_ERROR(esp_wifi_ap_get_sta_list(&associated), TAG, "check idle");
        if (associated.num) return ESP_ERR_INVALID_STATE;
        ESP_RETURN_ON_ERROR(esp_wifi_set_channel(network.channel, WIFI_SECOND_CHAN_NONE),
                            TAG, "startup channel");
        ESP_RETURN_ON_ERROR(esp_wifi_get_channel(&ch, &secondary), TAG, "confirm channel");
    }
    ESP_RETURN_ON_ERROR(esp_wifi_get_bandwidth(WIFI_IF_AP, &width), TAG, "width check");
    // No HT40 peer may be associated yet. A narrower readback is reported
    // to the UI and re-checked at /keep, not treated as an immediate boot loop.
    if (mode != WIFI_BAND_MODE_5G_ONLY || ch != network.channel ||
        (width != WIFI_BW20 && !(network.ht40 && width == WIFI_BW40)))
        return ESP_ERR_INVALID_STATE;
    const uint8_t an = WIFI_PROTOCOL_11A | WIFI_PROTOCOL_11N;
    if ((network.legacy || network.ac) &&
        (esp_wifi_get_protocol(WIFI_IF_AP, &proto) != ESP_OK ||
         proto != (network.ac ? (an | WIFI_PROTOCOL_11AC) : an))) return ESP_ERR_INVALID_STATE;

    radio_tune();
    radio_stats_start();
    radio_rx_start();
    uint32_t hz=0;
    if (esp_clk_tree_src_get_freq_hz(SOC_MOD_CLK_CPU, ESP_CLK_TREE_SRC_FREQ_PRECISION_CACHED,&hz)==ESP_OK)
        data.link.cpu_hz=hz;
    stage = 8;
    // DHCP is deliberately stopped during IP setup. Don't assume it auto-started.
    for (int i = 0; i < 250; ++i) {
        if (esp_netif_is_netif_up(net)) {
            esp_netif_dhcp_status_t status;
            ESP_RETURN_ON_ERROR(esp_netif_dhcps_get_status(net, &status), TAG, "DHCP");
            if (status != ESP_NETIF_DHCP_STARTED) {
                esp_err_t err = esp_netif_dhcps_start(net);
                if (err != ESP_OK && err != ESP_ERR_ESP_NETIF_DHCP_ALREADY_STARTED) return err;
            } else {
                uint8_t offer_router = 0;
                ESP_RETURN_ON_ERROR(esp_netif_dhcps_option(net, ESP_NETIF_OP_GET,
                    ESP_NETIF_ROUTER_SOLICITATION_ADDRESS, &offer_router, sizeof(offer_router)),
                    TAG, "read DHCP router option");
                if ((offer_router != 0) == (network.local_only != 0)) return ESP_ERR_INVALID_STATE;
                xSemaphoreTake(lock, portMAX_DELAY);
                uint32_t at = millis_now();
                data.session.dhcp = at;
                note(&data, at, "dhcp", 0, ch);
                recorder_sync(&data, &warm, at);
                xSemaphoreGive(lock);
                return ESP_OK;
            }
        }
        vTaskDelay(pdMS_TO_TICKS(20));
    }
    return ESP_ERR_TIMEOUT;
}

// The application task has low priority. No packet processing hooks, STA scans,
// speed test traffic, filesystem I/O or per-sample allocations on this path.
static uint16_t millis_bounded(uint32_t ms) { return ms>UINT16_MAX?UINT16_MAX:(uint16_t)ms; }
static void track_duration(uint32_t since)
{
    uint16_t d=millis_bounded(millis_now()-since);
    if (d>data.perf.sample_max_ms) data.perf.sample_max_ms=d;
}
// Idle-task accounting includes some ISR time. It is a scheduler indicator,
// not a CPU utilization meter. Fixed-clock C5, one core, 64-bit microseconds.
static void link_tick(uint32_t at, radio_rx_t rx)
{
#if CONFIG_FREERTOS_GENERATE_RUN_TIME_STATS && CONFIG_FREERTOS_RUN_TIME_STATS_USING_ESP_TIMER
    _Static_assert(sizeof(ulTaskGetIdleRunTimeCounter())==8,"require 64-bit runtime statistics");
    uint64_t idle=ulTaskGetIdleRunTimeCounter();
    record_link(&data,at,rx,(uint64_t)esp_timer_get_time(),idle);
#else
    record_link(&data,at,rx,0,0);
#endif
}
static void fast_sample(void)
{
    uint32_t started=millis_now();
    radio_stats_t tx = radio_stats_read();
    radio_detail_t detail = radio_detail_read_cached();
    radio_rx_t rx=radio_rx_read();
    unsigned free_bytes = heap_caps_get_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
    xSemaphoreTake(lock, portMAX_DELAY);
    uint32_t at=millis_now();
    record_detail(&data,at,detail);
    record_counters(&data,at,tx,free_bytes);
    link_tick(at,rx);
    track_duration(started);
    xSemaphoreGive(lock);
}

// Full heap walking and repeated calls to read an unchanged 20 MHz PHY
// do not belong on every slow tick. Radio checks at /keep stay uncached.
typedef struct {
    uint32_t radio_at, heap_at, events, detail_at;
    bool settle;
    bool initialized, valid;
    int count;
} sample_cache_t;
// Read the SDK-negotiated width, not capability flags. Check the association
// on both sides of the private getter. Never retain an AID, MAC or width on error.
static uint8_t peer_width(const uint8_t *mac)
{
    uint16_t first=0, last=0;
    uint8_t raw=0;
    if (esp_wifi_ap_get_sta_aid(mac,&first)!=ESP_OK || !first || first>UINT8_MAX ||
        esp_wifi_internal_get_negotiated_bandwidth(WIFI_IF_AP,(uint8_t)first,&raw)!=ESP_OK ||
        esp_wifi_ap_get_sta_aid(mac,&last)!=ESP_OK || first!=last) return 0;
    return raw==WIFI_BW20 ? 20 : raw==WIFI_BW40 && network.ht40 ? 40 : 0;
}
static bool sample(unsigned lag, sample_cache_t *cache)
{
    uint32_t started = millis_now();
    wifi_sta_list_t stations = {0};
    reading_t reads[CL_CLIENTS] = {0};
    int count = -1;
    if (esp_wifi_ap_get_sta_list(&stations) == ESP_OK) {
        count = stations.num < CL_CLIENTS ? stations.num : CL_CLIENTS;
        for (int i = 0; i < count; i++) {
            const wifi_sta_info_t *s = &stations.sta[i];
            memcpy(reads[i].mac, s->mac, 6);
            reads[i].rssi = s->rssi;
            reads[i].phy = (s->phy_11a ? WIFI_PROTOCOL_11A : 0) |
                           (s->phy_11n ? WIFI_PROTOCOL_11N : 0) |
                           (s->phy_11ac ? WIFI_PROTOCOL_11AC : 0) |
                           (s->phy_11ax ? WIFI_PROTOCOL_11AX : 0);
        }
    }
    xSemaphoreTake(lock,portMAX_DELAY);
    uint32_t events=data.events_total;
    xSemaphoreGive(lock);
    bool changed=!cache->initialized || events!=cache->events || cache->count!=count;
    bool sprint = fast_profile(network.profile) && count >= 2;
    bool refresh=changed || !cache->valid || network.ht40 || started-cache->radio_at>=(sprint?60000U:30000U);
    bool walk=changed || count<2 || started-cache->heap_at>=(sprint?30000U:10000U);
    bool details=changed || started-cache->detail_at>=(cache->settle?4000U:sprint?60000U:30000U);
    int8_t live=0;
    if (details) {
        if (esp_wifi_get_max_tx_power(&live)!=ESP_OK || live<8 || live>84) live=0;
        for (int i=0;i<count;i++) {
            reads[i].width_checked=true;
            reads[i].width=peer_width(reads[i].mac);
        }
        cache->detail_at=started;
        cache->settle=changed;
    }
    cache->initialized=true; cache->events=events; cache->count=count;
    radio_observation_t observed={0};
    uint8_t protocols=0;
    if (refresh) {
        observed=observe_radio(&protocols);
        cache->radio_at=started;
        cache->valid=observed.primary && observed.width && protocols;
    }
    // TX statistics have a single reader: the monitor task.
    radio_stats_t tx = radio_stats_read();
    radio_detail_t detail = radio_detail_read_cached();
    radio_rx_t rx=radio_rx_read();
    const uint32_t caps = MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT;
    multi_heap_info_t heap={0};
    if (walk) {
        heap_caps_get_info(&heap,caps);
        cache->heap_at=started;
    } else {
        heap.total_free_bytes=heap_caps_get_free_size(caps);
        heap.minimum_free_bytes=heap_caps_get_minimum_free_size(caps);
    }
    xSemaphoreTake(lock, portMAX_DELAY);
    uint32_t at = millis_now();
    data.tx_points[data.tx_next] = (tx_point_t){ .at = at, .tx = tx };
    data.tx_next = (data.tx_next + 1) % CL_TX_RING;
    if (data.tx_count < CL_TX_RING) data.tx_count++;
    if (refresh) {
        data.observed = observed;
        data.perf.protocols = protocols;
    }
    record_detail(&data,at,detail);
    record_counters(&data, at, tx, heap.total_free_bytes);
    if (details) {
        data.tx_live=live;
        data.live_at=live?at:0;
        if (events!=data.events_total)
            for (int i=0;i<count;i++) reads[i].width=0;
    }
    record_sample(&data, at, reads, count, heap.total_free_bytes, heap.minimum_free_bytes,
                  walk?heap.largest_free_block:data.largest, lag + (uint32_t)(at - started));
    link_tick(at,rx);
    // Retain the last two fully observed peers (connection IDs, not MACs).
    if (count==2 && data.count==2) {
        unsigned n=0;
        uint8_t ids[2],phy[2],widths[2];
        for (unsigned i=0;i<CL_CLIENTS && n<2;i++) {
            const client_t *s=data.stations+i;
            if (s->id && !s->misses && s->id<=UINT8_MAX) {
                ids[n]=(uint8_t)s->id; widths[n]=s->width; phy[n++]=s->phy;
            }
        }
        if (n==2) {
            if (details || memcmp(data.perf.ids,ids,2)) {
                memcpy(data.link.dual_width,widths,2);
                data.link.dual_width_at=at;
            }
            memcpy(data.perf.ids,ids,2);
            memcpy(data.perf.phy,phy,2);
        }
    }
    recorder_sync(&data, &warm, at);
    bool dual = data.count >= 2;
    track_duration(started);
    bool save_log = journal_prepare(&data, at);
    saving_log = save_log;
    xSemaphoreGive(lock);
    if (save_log) {
        uint32_t start = millis_now();
        int result = journal_save();
        uint32_t elapsed = millis_now() - start;
        xSemaphoreTake(lock, portMAX_DELAY);
        journal_finish(result, elapsed);
        // Persist *previous* writes at the next checkpoint. Never write a
        // second time just to report the cost of this write.
        if (!data.perf.flash_known || elapsed>data.perf.flash_max_ms) {
            data.perf.flash_known=1; data.perf.flash_at=start;
            data.perf.flash_max_ms=millis_bounded(elapsed);
        }
        saving_log = false;
        xSemaphoreGive(lock);
    }
    return dual;
}
static void monitor(void)
{
    // Skip missed intervals instead of firing a burst of catch-up jobs.
    _Static_assert(CL_PERIOD % CL_FAST_MS == 0, "integer monitor cadence");
    sample_cache_t cache={0};
    uint32_t due = millis_now(), full = due, period = CL_PERIOD;
    for (;;) {
        int32_t diff = (int32_t)(millis_now() - due);
        if (diff < 0) {
            vTaskDelay(pdMS_TO_TICKS((unsigned)(-diff)) + 1);
            continue;
        }
        uint32_t tick = millis_now(), skipped = 0;
        if (due == full || (int32_t)(tick - full) >= 0) {
            // A late wake can skip several pending short samples before
            // the full one. Count those once, without issuing catch-up I/O.
            skipped = (full - due) / CL_FAST_MS;
            bool dual = sample(tick - full,&cache);
            period = dual ? CL_FAST_MS : CL_PERIOD;
            due = full + period;
            full += CL_PERIOD;
        } else {
            fast_sample();
            due += CL_FAST_MS;
        }
        uint32_t now = millis_now();
        if ((int32_t)(now - full) >= 0) {
            skipped += 1 + (now - due) / period;
            // Re-anchor both clocks after a long block. Preserve the short
            // cadence for a connected pair instead of imposing a 2s blind spot.
            due = now + period;
            full = now + CL_PERIOD;
        } else {
            while ((int32_t)(now - due) >= 0) { due += CL_FAST_MS; ++skipped; }
        }
        if (skipped) {
            xSemaphoreTake(lock,portMAX_DELAY);
            data.perf.skipped=millis_bounded(data.perf.skipped+skipped);
            xSemaphoreGive(lock);
        }
    }
}

void app_main(void)
{
    esp_reset_reason_t why = esp_reset_reason();
    bool fallback = why == ESP_RST_SW && rescue == RECOVERY_REQUEST;
    rescue = 0;
    update_init();
    lock = xSemaphoreCreateMutex();
    stage = 1;
    esp_err_t err = lock ? nvs_flash_init() : ESP_ERR_NO_MEM;
    if (err == ESP_OK) err = load_network();
    if (err == ESP_OK && !valid_network(&network)) err = ESP_ERR_INVALID_STATE;
    if (err != ESP_OK) {
        boot_failure(err);
        ESP_LOGE(TAG, "Init failed. NVS has NOT been erased.");
        failed_boot();
        return;
    }
    // Do not get stuck re-entering the largest profile after a watchdog or panic.
    if ((network.profile == PROFILE_TURBO || network.profile == PROFILE_REALTIME ||
         fast_profile(network.profile)) && (why == ESP_RST_PANIC ||
        why == ESP_RST_CPU_LOCKUP || why == ESP_RST_INT_WDT ||
        why == ESP_RST_TASK_WDT || why == ESP_RST_WDT)) fallback = true;
    if (fallback && !trying_network() && !updating()) {
        use_recovery();
    } else fallback = false;
    bool retain = why == ESP_RST_SW || why == ESP_RST_PANIC ||
                  why == ESP_RST_INT_WDT || why == ESP_RST_TASK_WDT || why == ESP_RST_WDT;
    recorder_init(&data, &warm, retain, esp_random(), &network);
    data.safe = fallback;
    if (fallback) note(&data, millis_now(), "rescue", 0, 0);
    stage = 2;
    // Allocate the bounded cold block before driver initialization to avoid
    // dependence on a large contiguous allocation during projection.
    err = dashboard_init() ? esp_netif_init() : ESP_ERR_NO_MEM;
    if (err == ESP_OK) err = esp_event_loop_create_default();
    if (err != ESP_OK) {
        boot_failure(err);
        failed_boot();
        return;
    }
    esp_netif_t *ap = esp_netif_create_default_wifi_ap();
    err = ap ? start_wifi(ap) : ESP_ERR_NO_MEM;
    if (err != ESP_OK) {
        boot_failure(err);
        ESP_LOGE(TAG, "5 GHz AP failed: %s", esp_err_to_name(err));
        esp_wifi_stop();
        if (trying_network() || updating()) { failed_boot(); return; }
        if (!fallback) {
            rescue = RECOVERY_REQUEST;
            esp_restart();
        }
        return;
    }
    stage = 9;
    journal_init(reset_type(), updating() || trying_network());
    err = console_start(ap);
    if (err != ESP_OK) {
        boot_failure(err);
        ESP_LOGE(TAG, "console failed: %s", esp_err_to_name(err));
        if (!fallback && !trying_network() && !updating()) {
            rescue = RECOVERY_REQUEST;
            esp_restart();
            return;
        }
        failed_boot();
        return;
    }
    // This single line is emitted only after the control page is ready. Times
    // are relative to the app clock; a cold power-on also includes ROM and loader.
    xSemaphoreTake(lock, portMAX_DELAY);
    uint32_t ap_ms = data.session.ap, lease_ms = data.session.dhcp;
    xSemaphoreGive(lock);
    printf("CL3 READY %u %u %u %u %u %u\n", (unsigned)millis_now(),
           (unsigned)ap_ms, (unsigned)lease_ms, (unsigned)network.channel,
           (unsigned)network.profile, (unsigned)fallback);
    fflush(stdout);
    monitor();
}
