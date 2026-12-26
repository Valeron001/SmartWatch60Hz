idf_component_register(
    SRCS "main.cpp" "recovery_ui.cpp"
    INCLUDE_DIRS "."
    PRIV_REQUIRES app_update esp_driver_gpio esp_driver_i2c esp_event esp_http_client esp_https_ota esp_netif esp_system esp_timer esp_wifi log lwip mbedtls nvs_flash uni_diag_journal uni_display_raw
)
