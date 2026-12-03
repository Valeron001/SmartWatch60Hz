idf_component_register(
    SRCS "uni_ui.cpp"
    INCLUDE_DIRS "include"
    PRIV_REQUIRES uni_display_v2 uni_display_raw esp_timer esp_driver_gpio esp_driver_i2c log
)
