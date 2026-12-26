idf_component_register(
    SRCS "uni_ttcounter_ble.cpp"
    INCLUDE_DIRS "include"
    PRIV_REQUIRES bt nvs_flash log uni_radio uni_ble_core uni_diag_journal
)
