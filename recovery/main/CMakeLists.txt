idf_component_register(
    SRCS "main.cpp"
    INCLUDE_DIRS "."
    PRIV_REQUIRES app_update esp_event esp_http_client esp_https_ota esp_netif esp_system esp_wifi log lwip mbedtls nvs_flash
)
