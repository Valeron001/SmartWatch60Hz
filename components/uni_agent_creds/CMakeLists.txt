idf_component_register(
    SRCS "uni_agent_creds.cpp"
    INCLUDE_DIRS "include"
    PRIV_REQUIRES uni_wifi esp_http_client mbedtls json nvs_flash log esp_hw_support esp_system
)
