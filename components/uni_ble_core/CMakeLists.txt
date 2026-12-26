idf_component_register(
    SRCS "uni_ble_core.cpp"
    INCLUDE_DIRS "include"
    REQUIRES bt
    PRIV_REQUIRES freertos log uni_diag_journal
)
