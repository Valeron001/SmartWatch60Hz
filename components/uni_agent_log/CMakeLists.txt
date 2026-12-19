idf_component_register(
    SRCS "uni_agent_log.cpp"
    INCLUDE_DIRS "include"
    PRIV_REQUIRES uni_wifi nvs_flash esp_http_client esp_timer json esp_app_format esp_hw_support esp_system mbedtls
)
