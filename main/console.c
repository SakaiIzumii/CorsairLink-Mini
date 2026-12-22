#include <stdio.h>
#include <string.h>
#include "esp_app_desc.h"
#include "esp_http_server.h"
#include "esp_system.h"
#include "esp_heap_caps.h"
#include "esp_wifi.h"
#include "esp_timer.h"
#include "cl.h"
#include "journal.h"

extern const char page[] asm("_binary_index_html_start");
static esp_netif_t *ap;
static esp_timer_handle_t reboot;
static int64_t deadline;
static bool restarting;
// The published history and its HTTP snapshot are separate, cold objects.
// Only the HTTP worker uses the snapshot. Never put OTA bytes, actual
// driver buffers, the event recorder or the NVS staging blob in PSRAM.
typedef struct {
    metrics_t state;
    session_t previous[CL_PREVIOUS];
    struct journal log, published;
} dashboard_t;
static dashboard_t *dashboard;
static bool external_dashboard;
static ota_block_t upload;
bool dashboard_init(void)
{
    if (dashboard) return true;
    dashboard=heap_caps_calloc(1,sizeof(*dashboard),MALLOC_CAP_SPIRAM|MALLOC_CAP_8BIT);
    external_dashboard=dashboard!=NULL;
    if (!dashboard)
        dashboard=heap_caps_calloc(1,sizeof(*dashboard),MALLOC_CAP_INTERNAL|MALLOC_CAP_8BIT);
    if (dashboard) journal_bind(&dashboard->published);
    return dashboard!=NULL;
}
static unsigned remaining(void)
{
    int64_t left = deadline - esp_timer_get_time();
    return left > 0 ? (unsigned)((left + 999999) / 1000000) : 0;
}
const char *reset_type(void)
{
    switch (esp_reset_reason()) {
    case ESP_RST_POWERON: return "power";
    case ESP_RST_SW: return "software";
    case ESP_RST_BROWNOUT: return "brownout";
    case ESP_RST_PWR_GLITCH: return "glitch";
    case ESP_RST_PANIC: case ESP_RST_CPU_LOCKUP: return "panic";
    case ESP_RST_INT_WDT: case ESP_RST_TASK_WDT: case ESP_RST_WDT: return "watchdog";
    default: return "other";
    }
}
static void headers(httpd_req_t *r, const char *mime)
{
    httpd_resp_set_type(r, mime);
    httpd_resp_set_hdr(r, "Cache-Control", "no-store");
    httpd_resp_set_hdr(r, "X-Frame-Options", "DENY");
    httpd_resp_set_hdr(r, "X-Content-Type-Options", "nosniff");
}
static bool local_host(httpd_req_t *r)
{
    char host[32];
    return httpd_req_get_hdr_value_str(r, "Host", host, sizeof(host)) == ESP_OK &&
           (!strcmp(host, CL_HOST) || !strcmp(host, CL_HOST ":80"));
}
static esp_err_t index_get(httpd_req_t *r)
{
    if (!local_host(r)) return httpd_resp_send_err(r, HTTPD_403_FORBIDDEN, "IP only");
    headers(r, "text/html; charset=utf-8");
    httpd_resp_set_hdr(r, "Content-Security-Policy",
        "default-src 'none'; script-src 'unsafe-inline'; style-src 'unsafe-inline'; "
        "img-src 'self' data:; connect-src 'self'; frame-ancestors 'none'; base-uri 'none'; form-action 'none'");
    return httpd_resp_sendstr(r, page);
}
static bool send_part(void *arg, const char *buf, size_t n)
{
    return httpd_resp_send_chunk((httpd_req_t *)arg, buf, n) == ESP_OK;
}
// A zero result means no valid secondary was observed, not a guessed pair.
static unsigned secondary_number(uint8_t primary, wifi_second_chan_t side)
{
    if (side == WIFI_SECOND_CHAN_ABOVE && (primary == 149 || primary == 157)) return primary + 4;
    if (side == WIFI_SECOND_CHAN_BELOW && (primary == 153 || primary == 161)) return primary - 4;
    return 0;
}

// Same decision for /state, /report.json and /keep. Missing and contradictory
// secondary channels used to collapse to the same zero in the UI.
typedef struct {
    uint8_t ch, proto;
    unsigned width, side, secondary;
    bool five;
} readback_t;
static const char *read_radio(readback_t *out)
{
    *out = (readback_t){0};
    wifi_band_mode_t band = WIFI_BAND_MODE_5G_ONLY;
    wifi_bandwidth_t bw = WIFI_BW20;
    wifi_second_chan_t side = WIFI_SECOND_CHAN_NONE;
    bool channel = esp_wifi_get_channel(&out->ch, &side) == ESP_OK;
    bool have_band = esp_wifi_get_band_mode(&band) == ESP_OK;
    bool have_width = esp_wifi_get_bandwidth(WIFI_IF_AP, &bw) == ESP_OK;
    bool protocol = esp_wifi_get_protocol(WIFI_IF_AP, &out->proto) == ESP_OK;
    out->side = side == WIFI_SECOND_CHAN_NONE ? 0 : side == WIFI_SECOND_CHAN_ABOVE ? 1 :
                side == WIFI_SECOND_CHAN_BELOW ? 2 : 255;
    out->secondary = secondary_number(out->ch, side);
    out->width = !have_width ? 0 : bw == WIFI_BW20 ? 20 : bw == WIFI_BW40 ? 40 : 0;
    out->five = have_band && band == WIFI_BAND_MODE_5G_ONLY && channel && valid_channel(out->ch);
    if (!channel || !have_band || !have_width || !protocol) return "unavailable";
    if (band != WIFI_BAND_MODE_5G_ONLY) return "band";
    if (!out->five || out->ch != network.channel) return "channel";
    const uint8_t an = WIFI_PROTOCOL_11A | WIFI_PROTOCOL_11N;
    const uint8_t expected = network.legacy ? an :
        (an | WIFI_PROTOCOL_11AC | (network.ac ? 0 : WIFI_PROTOCOL_11AX));
    if (out->proto != expected) return "protocol";
    if (out->width != (network.ht40 ? 40u : 20u)) return "width";
    if (out->side && (!network.ht40 || !out->secondary)) return "side";
    return "ok";
}

radio_observation_t observe_radio(uint8_t *proto)
{
    readback_t r;
    if (!strcmp(read_radio(&r), "unavailable") || !r.five)
        return (radio_observation_t){.side=255};
    *proto = r.proto;
    return (radio_observation_t){r.ch, r.width, r.secondary, r.side};
}

static esp_err_t state_get(httpd_req_t *r)
{
    if (!local_host(r)) return httpd_resp_send_err(r, HTTPD_403_FORBIDDEN, "IP only");
    // One HTTPD worker. Lock for a bounded copy only, never across a network send.
    metrics_t *copy = &dashboard->state;
    snapshot(copy, dashboard->previous, &dashboard->log);
    esp_netif_dhcp_status_t status;
    readback_t actual;
    const char *why = read_radio(&actual);
    // Continue to serve recovery controls even on a failed driver read.
    bool serving = esp_netif_dhcps_get_status(ap, &status) == ESP_OK && status == ESP_NETIF_DHCP_STARTED;
    view_t view = {
        .version = esp_app_get_description()->version, .slot = slot_name(),
        .reset = reset_type(),  .now = millis_now(), .channel = actual.ch,
        .width = actual.width, .protocols = actual.proto, .raw_side = actual.side, .radio_reason = why,
        .ht40 = network.ht40, .ac = network.ac, .secondary = actual.secondary,
        .lab = lab_id()[0] ? remaining() : 0, .lab_id = lab_id(),
        .trial = trying_network() && !lab_id()[0] ? remaining() : 0, .update = updating() ? remaining() : 0,
        .serving = serving, .five = actual.five,
        .gateway = !network.local_only, .legacy = network.legacy,
        .ready_to_update = valid_slot() && !trying_network() && !restarting && !copy->safe,
        .local_ssid = network.ssid, .data = copy, .previous = dashboard->previous, .history = &dashboard->log,
        .external_scratch=external_dashboard, .scratch_bytes=sizeof(*dashboard)
    };
    headers(r, "application/json");
    bool shared = r->user_ctx != NULL;
    if (shared) httpd_resp_set_hdr(r, "Content-Disposition", "attachment; filename=CorsairLink-AP.json");
    if (!serialize_view(&view, shared, send_part, r)) return ESP_FAIL;
    return httpd_resp_send_chunk(r, NULL, 0);
}
static void restart_now(void *arg) { esp_restart(); }
static bool same_origin(httpd_req_t *r)
{
    char origin[48], action[12];
    return local_host(r) &&
           httpd_req_get_hdr_value_str(r, "Origin", origin, sizeof(origin)) == ESP_OK &&
           !strcmp(origin, "http://" CL_HOST) &&
           httpd_req_get_hdr_value_str(r, "X-CL-Action", action, sizeof(action)) == ESP_OK &&
           !strcmp(action, "local");
}
// Keep changes local to this Wi-Fi network and reject stale pages after a
// reboot. The boot number is a freshness check, NOT an authentication token.
static bool current_page(httpd_req_t *r)
{
    char label[12], expected[12];
    snprintf(expected, sizeof(expected), "%u", (unsigned)current_boot());
    return httpd_req_get_hdr_value_str(r, "X-CL-Boot", label, sizeof(label)) == ESP_OK &&
           !strcmp(label, expected);
}
static bool parse_network(httpd_req_t *r, network_t *next)
{
    char channel[4], profile[12], legacy[2], local[2], ht40[2], ac[2] = "0";
    memset(next, 0, sizeof(*next));
    next->format = CL_NET_FORMAT;
#define GET(k, dest) (httpd_req_get_hdr_value_str(r, "X-CL-" k, dest, sizeof(dest)) == ESP_OK)
    if (!GET("SSID", next->ssid) || !GET("Channel", channel) || !GET("Profile", profile) ||
        !GET("Legacy", legacy) || !GET("HT40", ht40) || !GET("Local", local)) return false;
    // Omitted by older pages. Never accept AC combined with legacy or HT40.
    if (httpd_req_get_hdr_value_len(r, "X-CL-AC") && !GET("AC", ac)) return false;
    if (strcmp(ac, "0") && strcmp(ac, "1")) return false;
    next->ac = ac[0] == '1';
    if (httpd_req_get_hdr_value_len(r, "X-CL-Password")) {
        if (!GET("Password", next->password)) return false;
    } else {
        strcpy(next->password, network.password);
    }
#undef GET
    if (strlen(channel) != 3 || strspn(channel, "0123456789") != 3 ||
        (strcmp(ht40, "0") && strcmp(ht40, "1")) ||
        (strcmp(legacy, "0") && strcmp(legacy, "1")) || (strcmp(local, "0") && strcmp(local, "1")))
        return false;
    unsigned ch = (unsigned)((channel[0]-'0')*100 + (channel[1]-'0')*10 + channel[2]-'0');
    if (!valid_channel(ch)) return false;
    next->channel = (uint8_t)ch;
    next->legacy = legacy[0] == '1';
    next->ht40 = ht40[0] == '1';
    next->local_only = local[0] == '1';
    next->profile = PROFILE_COUNT;
    for (unsigned i = 0; i < PROFILE_COUNT; ++i)
        if (!strcmp(profile, tuning[i].name)) next->profile = i;
    return valid_network(next);
}
static esp_err_t reject(httpd_req_t *r, httpd_err_code_t status, const char *reason)
{
    esp_err_t e = httpd_resp_send_err(r, status, reason);
    // Don't retain a connection with a partially consumed firmware request.
    return r->content_len ? ESP_FAIL : e;
}
static esp_err_t send_ok(httpd_req_t *r, const char *body)
{
    headers(r, "application/json");
    return httpd_resp_sendstr(r, body);
}
static esp_err_t commit_trial(httpd_req_t *r, bool app)
{
    // Leave the timer armed when radio state cannot be confirmed.
    if (!app && trying_network()) {
        readback_t actual;
        const char *why = read_radio(&actual);
        // Point-in-time acceptance gate, not a permanent heap reservation.
        // Leave the countdown and immediate revert operational on refusal.
        if (!strcmp(why,"ok") && fast_profile(network.profile)) {
            multi_heap_info_t info={0};
            heap_caps_get_info(&info,MALLOC_CAP_INTERNAL|MALLOC_CAP_8BIT);
            if (info.total_free_bytes < 32U*1024 || info.largest_free_block < 8U*1024)
                why="memory";
        }
        if (strcmp(why, "ok")) {
            char msg[32];
            snprintf(msg, sizeof(msg), "radio-%s", why);
            return reject(r, HTTPD_400_BAD_REQUEST, msg);
        }
    }
    if ((app ? !updating() : !trying_network()) || remaining() < 3 ||
        esp_timer_stop(reboot) != ESP_OK)
        return reject(r, HTTPD_400_BAD_REQUEST, "expired");
    esp_err_t err = app ? accept_update() : keep_network();
    if (err != ESP_OK) {
        deadline = esp_timer_get_time() + 3000000;
        if (esp_timer_start_once(reboot, 3000000) != ESP_OK) esp_restart();
        return reject(r, HTTPD_500_INTERNAL_SERVER_ERROR, "commit");
    }
    log_pause(false);
    deadline = 0;
    return send_ok(r, "{\"kept\":true}");
}

// A trial is one-shot. pending7 has already been consumed on boot. Reset
// without keep/accept restores the saved network or triggers IDF OTA rollback.
// Do not touch NVS, the application slots, or a Mac-managed temporary step.
static esp_err_t discard_trial(httpd_req_t *r)
{
    if (lab_id()[0] || (!updating() && !trying_network()) || remaining() < 3 ||
        esp_timer_stop(reboot) != ESP_OK)
        return reject(r, HTTPD_400_BAD_REQUEST, "expired");
    restarting = true;
    deadline = esp_timer_get_time() + 1500000;
    if (esp_timer_start_once(reboot, 1500000) != ESP_OK) {
        esp_restart();
        return ESP_FAIL;
    }
    return send_ok(r, "{\"restart\":true}");
}

// A local Mac controller can request temporary steps with exactly two peers.
// Nothing here can change the SSID, channel, passphrase, DHCP policy or NVS.
static esp_err_t lab_post(httpd_req_t *r)
{
    char mode[12], profile[12], id[17], boot[12], expected[12];
    bool active = lab_id()[0] != 0;
    if (updating() || recovery_mode() || !valid_slot() || (trying_network() && !active) ||
        (active && remaining() < 5) || (!active && esp_timer_is_active(reboot)))
        return reject(r, HTTPD_400_BAD_REQUEST, "trial");
    snprintf(expected, sizeof(expected), "%u", (unsigned)current_boot());
    if (httpd_req_get_hdr_value_str(r, "X-CL-Boot", boot, sizeof(boot)) != ESP_OK ||
        strcmp(boot, expected) ||
        httpd_req_get_hdr_value_str(r, "X-CL-Mode", mode, sizeof(mode)) != ESP_OK ||
        httpd_req_get_hdr_value_str(r, "X-CL-Step", id, sizeof(id)) != ESP_OK)
        return reject(r, HTTPD_400_BAD_REQUEST, "stale");
    if (!strcmp(mode, "restore")) {
        if (!active || strcmp(id, lab_id())) return reject(r, HTTPD_400_BAD_REQUEST, "stale");
        clear_lab_request();
    } else {
        wifi_sta_list_t list = {0};
        if (esp_wifi_ap_get_sta_list(&list) != ESP_OK || list.num != 2)
            return reject(r, HTTPD_400_BAD_REQUEST, "clients");
        if (httpd_req_get_hdr_value_str(r, "X-CL-Profile", profile, sizeof(profile)) != ESP_OK)
            return reject(r, HTTPD_400_BAD_REQUEST, "profile");
        unsigned p = 0;
        while (p < PROFILE_COUNT && strcmp(profile, tuning[p].name)) ++p;
        unsigned m = !strcmp(mode, "mixed") ? 0 : !strcmp(mode, "legacy") ? 1 :
                     !strcmp(mode, "ht40") ? 2 : 3;
        if (stage_lab(id, p, m) != ESP_OK)
            return reject(r, HTTPD_400_BAD_REQUEST, "lab");
    }
    if (active && esp_timer_stop(reboot) != ESP_OK) {
        clear_lab_request();
        return reject(r, HTTPD_500_INTERNAL_SERVER_ERROR, "timer");
    }
    restarting = true;
    if (esp_timer_start_once(reboot, 1500000ULL) != ESP_OK) {
        clear_lab_request();
        restarting = false;
        // If the previous trial timer could not be replaced, do not strand a lab profile.
        if (active) esp_restart();
        return reject(r, HTTPD_500_INTERNAL_SERVER_ERROR, "timer");
    }
    return send_ok(r, "{\"restart\":true}");
}

static esp_err_t action_post(httpd_req_t *r)
{
    bool update = !strcmp(r->uri, "/update");
    bool change = !strcmp(r->uri, "/network");
    bool confirm = !strcmp(r->uri, "/accept");
    if (!same_origin(r) || (!update && r->content_len))
        return reject(r, HTTPD_403_FORBIDDEN, "origin");
    if (restarting) return reject(r, HTTPD_400_BAD_REQUEST, "busy");
    if (!strcmp(r->uri, "/lab")) return lab_post(r);
    if (lab_id()[0]) return reject(r, HTTPD_400_BAD_REQUEST, "lab");
    const bool discard = !strcmp(r->uri, "/revert");
    if ((discard || change || confirm || !strcmp(r->uri, "/keep")) && !current_page(r))
        return reject(r, HTTPD_400_BAD_REQUEST, "stale");
    if (discard) return discard_trial(r);
    if (!strcmp(r->uri, "/keep") || confirm) return commit_trial(r, confirm);
    if (!strcmp(r->uri, "/mark")) {
        uint32_t at;
        if (!record_marker(&at)) return reject(r, HTTPD_400_BAD_REQUEST, "mark-rate");
        char result[64];
        snprintf(result, sizeof(result), "{\"at\":%u}", (unsigned)at);
        return send_ok(r, result);
    }
    if (updating() || trying_network() || esp_timer_is_active(reboot))
        return reject(r, HTTPD_400_BAD_REQUEST, "trial");
    if (change) {
        network_t next;
        if (!parse_network(r, &next) || stage_network(&next) != ESP_OK)
            return reject(r, HTTPD_400_BAD_REQUEST, "network");
    } else if (update) {
        char mime[40];
        if (httpd_req_get_hdr_value_str(r, "Content-Type", mime, sizeof(mime)) != ESP_OK ||
            strcmp(mime, "application/octet-stream")) return reject(r, HTTPD_400_BAD_REQUEST, "format");
        if (!log_pause(true)) return reject(r, HTTPD_400_BAD_REQUEST, "recording");
        update_status_t code = receive_update(r, &upload);
        if (code != UPDATE_OK) log_pause(false);
        static const char *errors[] = {"ok", "size", "image", "read", "flash", "signature", "slot", "clients", "retry"};
        if (code != UPDATE_OK) return reject(r, HTTPD_400_BAD_REQUEST, errors[code]);
    } else if (strcmp(r->uri, "/restart")) return reject(r, HTTPD_400_BAD_REQUEST, "unknown");

    restarting = true;
    if (esp_timer_start_once(reboot, 1500000ULL) != ESP_OK) {
        if (change) cancel_network();
        if (update) esp_restart(); // already selected a verified image
        restarting = false;
        return reject(r, HTTPD_500_INTERNAL_SERVER_ERROR, "timer");
    }
    return send_ok(r, "{\"restart\":true}");
}

esp_err_t console_start(esp_netif_t *net)
{
    if (!dashboard) return ESP_ERR_NO_MEM;
    ap = net;
    deadline = 0;
    restarting = false;
    const esp_timer_create_args_t timer = {.callback = restart_now, .name = "revert/restart"};
    esp_err_t rc = esp_timer_create(&timer, &reboot);
    if (rc != ESP_OK) return rc;
    if (trying_network() || updating()) {
        uint64_t us = (updating() ? CL_UPDATE_SECONDS : lab_id()[0] ? CL_LAB_SECONDS : CL_NETWORK_SECONDS) * 1000000ULL;
        deadline = esp_timer_get_time() + (int64_t)us;
        rc = esp_timer_start_once(reboot, us);
        if (rc != ESP_OK) return rc;
    }
    const httpd_uri_t routes[] = {
        {.uri="/", .method=HTTP_GET, .handler=index_get},
        {.uri="/state", .method=HTTP_GET, .handler=state_get},
        {.uri="/report.json", .method=HTTP_GET, .handler=state_get, .user_ctx=net},
        {.uri="/restart", .method=HTTP_POST, .handler=action_post},
        {.uri="/lab", .method=HTTP_POST, .handler=action_post},
        {.uri="/network", .method=HTTP_POST, .handler=action_post},
        {.uri="/revert", .method=HTTP_POST, .handler=action_post},
        {.uri="/keep", .method=HTTP_POST, .handler=action_post},
        {.uri="/mark", .method=HTTP_POST, .handler=action_post},
        {.uri="/update", .method=HTTP_POST, .handler=action_post},
        {.uri="/accept", .method=HTTP_POST, .handler=action_post}
    };
    httpd_config_t cfg = HTTPD_DEFAULT_CONFIG();
    cfg.stack_size = 10240;
    cfg.max_open_sockets = 4;
    cfg.max_uri_handlers = sizeof(routes) / sizeof(routes[0]);
    cfg.max_resp_headers = 6;
    cfg.recv_wait_timeout = 5;
    cfg.send_wait_timeout = 4;
    cfg.lru_purge_enable = true;
    httpd_handle_t http = NULL;
    rc = httpd_start(&http, &cfg);
    if (rc != ESP_OK) return rc;
    for (unsigned i = 0; i < sizeof(routes) / sizeof(routes[0]); ++i) {
        rc = httpd_register_uri_handler(http, &routes[i]);
        if (rc != ESP_OK) { httpd_stop(http); return rc; }
    }
    return ESP_OK;
}
