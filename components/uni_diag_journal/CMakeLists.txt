idf_component_register(
    SRCS "uni_diag_journal.cpp"
    INCLUDE_DIRS "include"
    PRIV_REQUIRES app_update esp_partition esp_app_format esp_hw_support esp_system esp_timer nvs_flash freertos log
)
