idf_component_register(
    SRCS "uni_display_raw.cpp"
    INCLUDE_DIRS "include"
    PRIV_REQUIRES esp_driver_spi esp_driver_gpio esp_hw_support esp_timer soc hal
)
