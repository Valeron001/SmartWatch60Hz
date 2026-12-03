idf_component_register(
    SRCS "uni_display_v2.cpp" "uni_display_v2_test.cpp"
    INCLUDE_DIRS "include"
    PRIV_REQUIRES esp_driver_spi esp_driver_gpio esp_timer esp_lcd waveshare__esp_lcd_sh8601
)
