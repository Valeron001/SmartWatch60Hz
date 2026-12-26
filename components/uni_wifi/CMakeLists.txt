idf_component_register(
    SRCS "uni_wifi.cpp"
    INCLUDE_DIRS "include"
    PRIV_REQUIRES esp_wifi esp_netif esp_event nvs_flash esp_https_ota esp_http_client mbedtls app_update esp_timer log lwip json uni_diag_journal
)
