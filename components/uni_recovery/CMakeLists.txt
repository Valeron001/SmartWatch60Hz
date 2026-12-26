idf_component_register(
    SRCS "uni_recovery.cpp"
    INCLUDE_DIRS "include"
    PRIV_REQUIRES app_update esp_partition esp_system freertos log nvs_flash uni_diag_journal uni_wifi
)
