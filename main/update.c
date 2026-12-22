#include <string.h>
#include "esp_app_desc.h"
#include "esp_app_format.h"
#include "esp_image_format.h"
#include "esp_ota_ops.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "esp_wifi.h"
#include "cl.h"

// Build must fail, not quietly accept arbitrary images, if an old sdkconfig is reused.
#if !CONFIG_SECURE_SIGNED_ON_UPDATE || !CONFIG_SECURE_SIGNED_ON_UPDATE_NO_SECURE_BOOT || \
    !CONFIG_SECURE_SIGNED_APPS_RSA_SCHEME || !CONFIG_BOOTLOADER_APP_ROLLBACK_ENABLE || \
    CONFIG_SECURE_BOOT || CONFIG_SECURE_FLASH_ENC_ENABLED
#error "Use a fresh sdkconfig with signed OTA, rollback and no eFuse provisioning."
#endif

static bool pending, valid;
// Failed flash writes must not be retried in a tight loop, even on a private LAN.
static int64_t next_write;
static const esp_partition_t *running;

void update_init(void)
{
    next_write = 0;
    running = esp_ota_get_running_partition();
    esp_ota_img_states_t state;
    bool known = running && esp_ota_get_state_partition(running, &state) == ESP_OK;
    pending = known && state == ESP_OTA_IMG_PENDING_VERIFY;
    valid = known && state == ESP_OTA_IMG_VALID;
}
bool updating(void) { return pending; }
bool valid_slot(void) { return valid; }
const char *slot_name(void)
{
    if (!running) return "?";
    if (running->subtype == ESP_PARTITION_SUBTYPE_APP_OTA_0) return "A";
    if (running->subtype == ESP_PARTITION_SUBTYPE_APP_OTA_1) return "B";
    return "?";
}
esp_err_t accept_update(void)
{
    if (!pending || trying_network()) return ESP_ERR_INVALID_STATE;
    esp_err_t err = esp_ota_mark_app_valid_cancel_rollback();
    if (err == ESP_OK) { valid = true; pending = false; }
    return err;
}
void failed_boot(void)
{
    // Network trial was consumed already. A pending app is ABORTED by the IDF
    // bootloader on reset, which selects the previous valid slot.
    if (pending || trying_network()) esp_restart();
}

static bool one_client(void)
{
    wifi_sta_list_t list = {0};
    return esp_wifi_ap_get_sta_list(&list) == ESP_OK && list.num == 1;
}
static bool read_exact(httpd_req_t *r, char *dst, size_t len, int64_t end_time)
{
    while (len > 0 && esp_timer_get_time() < end_time) {
        int n = httpd_req_recv(r, dst, len);
        if (n <= 0 || (size_t)n > len) return false;
        len -= (size_t)n;
        dst += n;
    }
    return len == 0;
}
static bool candidate_header(const unsigned char *p)
{
    esp_image_header_t image;
    esp_app_desc_t app;
    const esp_app_desc_t *self = esp_app_get_description();
    memcpy(&image, p, sizeof(image));
    memcpy(&app, p + sizeof(image) + sizeof(esp_image_segment_header_t), sizeof(app));
    return image.magic == ESP_IMAGE_HEADER_MAGIC && image.chip_id == ESP_CHIP_ID_ESP32C5 &&
           app.magic_word == ESP_APP_DESC_MAGIC_WORD && app.mmu_page_size == self->mmu_page_size &&
           app.spi_flash_mode == self->spi_flash_mode &&
           memchr(app.project_name, 0, sizeof(app.project_name)) &&
           !strcmp(app.project_name, self->project_name) &&
           memchr(app.version, 0, sizeof(app.version)) && version_newer(app.version, self->version);
}

update_status_t receive_update(httpd_req_t *r, ota_block_t *block)
{
    // Same origin + local action; firmware acceptance relies on signature and version, not a PIN.
    if (!valid || pending || trying_network() || recovery_mode() || !running || esp_ota_get_app_partition_count() != 2)
        return UPDATE_UNAVAILABLE;
    const esp_partition_t *next = esp_ota_get_next_update_partition(NULL);
    const esp_partition_t *boot = esp_ota_get_boot_partition();
    if (!boot || boot->address != running->address || !next || next->address == running->address ||
        next->type != ESP_PARTITION_TYPE_APP || next->size != running->size ||
        (next->subtype != ESP_PARTITION_SUBTYPE_APP_OTA_0 && next->subtype != ESP_PARTITION_SUBTYPE_APP_OTA_1))
        return UPDATE_UNAVAILABLE;
    if (!one_client()) return UPDATE_CLIENTS;
    // ESP-IDF signed app: a 64 KiB aligned image and exactly one 4 KiB signature sector.
    const size_t size = r->content_len;
    if (size < 0x11000 || size > next->size || (size & 0xffff) != 0x1000) return UPDATE_SIZE;
    if (esp_timer_get_time() < next_write) return UPDATE_RETRY;
    const int64_t deadline = esp_timer_get_time() + 90000000LL;
    // Only one HTTPD worker. Bound RAM independently of the image size.
    unsigned char *buf = block->bytes;
    if (!read_exact(r, (char *)buf, sizeof(block->bytes), deadline)) return UPDATE_READ;
    if (!candidate_header(buf)) return UPDATE_HEADER;

    next_write = esp_timer_get_time() + 30000000LL;
    esp_ota_handle_t handle;
    if (esp_ota_begin(next, OTA_WITH_SEQUENTIAL_WRITES, &handle) != ESP_OK) return UPDATE_FLASH;
    size_t done = 0;
    while (done < size) {
        size_t n = size - done > sizeof(block->bytes) ? sizeof(block->bytes) : size - done;
        if (done && !read_exact(r, (char *)buf, n, deadline)) {
            esp_ota_abort(handle);
            return UPDATE_READ;
        }
        if (esp_ota_write(handle, buf, n) != ESP_OK) {
            esp_ota_abort(handle);
            return UPDATE_FLASH;
        }
        done += n;
    }
    // esp_ota_end validates the RSA-3072 signature against the current signed
    // application. Also enforce the exact signed length, not just a valid prefix.
    if (esp_ota_end(handle) != ESP_OK) return UPDATE_INVALID;
    esp_partition_pos_t pos = {.offset = next->address, .size = next->size};
    esp_image_metadata_t meta = {0};
    if (esp_image_verify(ESP_IMAGE_VERIFY_SILENT, &pos, &meta) != ESP_OK ||
        meta.image_len != size) return UPDATE_INVALID;
    if (!one_client()) return UPDATE_CLIENTS;
    if (esp_ota_set_boot_partition(next) != ESP_OK) return UPDATE_FLASH;
    return UPDATE_OK;
}
