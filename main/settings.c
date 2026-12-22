#include <string.h>
#include "nvs.h"
#include "esp_attr.h"
#include "esp_system.h"
#include "cl.h"
#include "access.h"

#ifdef CL_BUILD_STAMP
// Kept in the image to bind the private connection card to this exact build.
// Random marker only; independent of the Wi-Fi password and never served.
static const char build_stamp[] __attribute__((used,retain)) = CL_BUILD_STAMP;
#endif

static const network_t defaults = {
    .ssid = CL_SSID, .password = CL_WIFI, .channel = CL_CHANNEL,
    .profile = PROFILE_REALTIME, .legacy = 1, .format = CL_NET_FORMAT
};
network_t network;
static bool trial, recovery;
bool recovery_mode(void) { return recovery; }
void use_recovery(void)
{
    network.channel = 149;
    network.profile = PROFILE_STOCK;
    network.legacy = 0;
    network.ht40 = 0;
    network.ac = 0;
    network.local_only = 0;
    recovery = true;
}
// A lab step is never a saved network. Pass a single use, non-secret
// label and two small enums through RTC only. No credentials or pointers.
// Consume BEFORE Wi-Fi init. On bad radio, cold start or timeout -> baseline.
typedef struct {
    uint32_t magic;
    uint8_t profile, mode, inverse_profile, inverse_mode;
    char id[17];
} lab_step_t;
static RTC_NOINIT_ATTR lab_step_t step;
static char active_lab[17];
#define LAB_STEP_MAGIC 0x4353051cU
const char *lab_id(void) { return active_lab; }
bool trying_network(void) { return trial || active_lab[0]; }
void clear_lab_request(void) { memset(&step, 0, sizeof(step)); }
static bool valid_lab(const lab_step_t *s)
{
    return s->magic == LAB_STEP_MAGIC && s->profile < PROFILE_COUNT && s->mode < 3 &&
           (s->profile ^ s->inverse_profile) == 255 && (s->mode ^ s->inverse_mode) == 255 &&
           !s->id[16] && strspn(s->id, "0123456789abcdef") == 16;
}
esp_err_t stage_lab(const char *id, unsigned profile, unsigned mode)
{
    if (trial || updating() || recovery || !valid_slot()) return ESP_ERR_INVALID_STATE;
    if (!id || strlen(id) != 16 || !strcmp(id, active_lab) || profile >= PROFILE_COUNT ||
        mode >= 3) return ESP_ERR_INVALID_ARG;
    lab_step_t tmp = {.magic = LAB_STEP_MAGIC, .profile = profile, .mode = mode,
                      .inverse_profile = (uint8_t)~profile, .inverse_mode = (uint8_t)~mode};
    memcpy(tmp.id, id, sizeof(tmp.id));
    if (!valid_lab(&tmp)) return ESP_ERR_INVALID_ARG;
    step = tmp;
    return ESP_OK;
}

static bool read_net(nvs_handle_t h, const char *key, network_t *out, unsigned format)
{
    network_t tmp = {0};
    size_t len = sizeof(tmp);
    if (nvs_get_blob(h, key, &tmp, &len) != ESP_OK) return false;
    if (format == 2 && len == offsetof(network_t, profile)) {
        tmp.format = CL_NET_FORMAT;
        tmp.profile = PROFILE_STOCK;
    } else if (format == 3 && len == offsetof(network_t, ht40) && tmp.format == 3) {
        tmp.format = CL_NET_FORMAT;  // old release always used 20 MHz
        tmp.ht40 = 0;
    } else if (format == 4 && len == offsetof(network_t, ac) && tmp.format == 4) {
        tmp.format = CL_NET_FORMAT;
        tmp.ac = 0;
    } else if (format != CL_NET_FORMAT || len != sizeof(tmp)) {
        return false;
    }
    if (!valid_network(&tmp)) return false;
    *out = tmp;
    return true;
}

// A trial must be consumed durably BEFORE we start it. No repeated bad boot after a reset.
// Never erase unrelated settings (e.g. stored PHY calibration) on NVS errors.
esp_err_t load_network(void)
{
    nvs_handle_t h;
    lab_step_t candidate = step;
    clear_lab_request();
    active_lab[0] = 0;
    network = defaults;
    trial = false;
    recovery = false;
    esp_err_t err = nvs_open("corsair", NVS_READWRITE, &h);
    if (err != ESP_OK) return err;
    // Never modify the predecessor's NVS, even during a pending first boot.
    // 0.8 through 1.0 share format 5. Keep all earlier pending keys inert.
    // Migrate the 0.6 daily preset; keep explicitly selected non-default modes.
    if (!read_net(h, "saved10", &network, CL_NET_FORMAT) &&
        !read_net(h, "saved9", &network, CL_NET_FORMAT) &&
        !read_net(h, "saved8", &network, CL_NET_FORMAT) &&
        !read_net(h, "saved7", &network, 4)) {
        if (read_net(h, "saved6", &network, 4)) {
            if (network.profile == PROFILE_TURBO && network.legacy && !network.ht40)
                network.profile = PROFILE_REALTIME;
        } else {
            if (!read_net(h, "saved4", &network, 4) &&
                !read_net(h, "saved3", &network, 3)) read_net(h, "saved", &network, 2);
            if (network.profile == PROFILE_BALANCED && !network.ht40) {
                network.profile = PROFILE_REALTIME;
                network.legacy = 1;
            }
        }
    }
    network_t next;
    if (!updating() && read_net(h, "pending10", &next, CL_NET_FORMAT)) {
        err = nvs_erase_key(h, "pending10");
        if (err == ESP_OK) err = nvs_commit(h);
        if (err == ESP_OK) {
            network = next;
            trial = true;
        }
    }
    nvs_close(h);
    if (err == ESP_OK && !trial && !updating() && valid_slot() &&
        esp_reset_reason() == ESP_RST_SW && valid_lab(&candidate)) {
        network.profile = candidate.profile;
        network.legacy = candidate.mode != 0;
        network.ht40 = candidate.mode == 2;
        network.ac = 0;
        memcpy(active_lab, candidate.id, sizeof(active_lab));
    }
    return err;
}

static esp_err_t save(const char *key, const network_t *value)
{
    nvs_handle_t h;
    esp_err_t err = nvs_open("corsair", NVS_READWRITE, &h);
    if (err != ESP_OK) return err;
    err = value ? nvs_set_blob(h, key, value, sizeof(*value)) : nvs_erase_key(h, key);
    if (err == ESP_OK) err = nvs_commit(h);
    nvs_close(h);
    return err;
}
esp_err_t cancel_network(void) { return save("pending10", NULL); }
esp_err_t stage_network(const network_t *next)
{
    if (trying_network() || updating()) return ESP_ERR_INVALID_STATE;
    if (!valid_network(next)) return ESP_ERR_INVALID_ARG;
    if (!recovery && !strcmp(next->ssid, network.ssid) && !strcmp(next->password, network.password) &&
        next->channel == network.channel && next->profile == network.profile &&
        next->legacy == network.legacy && next->ht40 == network.ht40 && next->ac == network.ac &&
        next->local_only == network.local_only) return ESP_ERR_INVALID_ARG;
    return save("pending10", next);
}
esp_err_t keep_network(void)
{
    if (!trial || updating()) return ESP_ERR_INVALID_STATE;
    esp_err_t ret = save("saved10", &network);
    if (ret == ESP_OK) trial = false;
    return ret;
}
