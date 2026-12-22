idf_component_register(
    SRCS "ap.c" "radio_stats.c" "journal.c" "model.c" "report.c" "settings.c" "console.c" "update.c"
    PRIV_REQUIRES esp_wifi esp_netif esp_timer nvs_flash esp_http_server esp_event
                  esp_hw_support esp_system esp_app_format app_update bootloader_support heap esp_psram
    LDFRAGMENTS "hotpath.lf"
    EMBED_TXTFILES "index.html"
)
