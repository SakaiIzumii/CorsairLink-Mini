#pragma once
#include "model.h"
#include "esp_err.h"
#include "esp_netif.h"
#include "esp_http_server.h"

extern network_t network;
esp_err_t load_network(void);
bool trying_network(void);
const char *lab_id(void);
void clear_lab_request(void);
esp_err_t stage_lab(const char *id, unsigned profile, unsigned mode);
uint32_t current_boot(void);
bool recovery_mode(void);
void use_recovery(void);
esp_err_t stage_network(const network_t *next);
esp_err_t keep_network(void);
esp_err_t cancel_network(void);
uint32_t millis_now(void);
radio_observation_t observe_radio(uint8_t *proto);
struct journal;
void snapshot(metrics_t *dst, session_t *previous, struct journal *history);
bool record_marker(uint32_t *at);
bool dashboard_init(void);
esp_err_t console_start(esp_netif_t *net);

typedef enum {
    UPDATE_OK, UPDATE_SIZE, UPDATE_HEADER, UPDATE_READ, UPDATE_FLASH,
    UPDATE_INVALID, UPDATE_UNAVAILABLE, UPDATE_CLIENTS, UPDATE_RETRY
} update_status_t;
void update_init(void);
bool updating(void);
bool valid_slot(void);
const char *slot_name(void);
esp_err_t accept_update(void);
void failed_boot(void);
typedef struct { unsigned char bytes[2048]; } ota_block_t;
update_status_t receive_update(httpd_req_t *r, ota_block_t *block);
