idf_component_register(
    SRCS "uni_ui.cpp" "assets/cyrillic_fonts.cpp" "assets/segments.cpp"
    EMBED_FILES "assets/watch_digits_face.bin"
    INCLUDE_DIRS "include" "assets"
    PRIV_REQUIRES uni_display_v2 uni_display_raw esp_timer esp_driver_gpio esp_driver_i2c log
)
