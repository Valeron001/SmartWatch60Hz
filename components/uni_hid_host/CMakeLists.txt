idf_component_register(
    SRCS "uni_hid_host.cpp"
    INCLUDE_DIRS "include"
    PRIV_REQUIRES bt esp_hid nvs_flash log uni_radio uni_ble_core
)
