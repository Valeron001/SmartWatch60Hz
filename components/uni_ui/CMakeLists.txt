if(CMAKE_SCRIPT_MODE_FILE)
    file(GLOB UNI_UI_APP_SRCS "apps/*.cpp")
else()
    file(GLOB UNI_UI_APP_SRCS CONFIGURE_DEPENDS "apps/*.cpp")
endif()

idf_component_register(
    SRCS "uni_ui.cpp" "uni_scene.cpp" ${UNI_UI_APP_SRCS}
         "assets/cyrillic_fonts.cpp"
         "assets/brookesia_fonts.cpp"
         "assets/segments.cpp"
         "assets/slipstream_glyphs.cpp"
    EMBED_FILES "assets/watch_digits_face.bin"
                "assets/tt_serve1.bin"
                "assets/tt_serve2.bin"
                "assets/ttc_icon.bin"
                "assets/hermes_icon.bin"
                "assets/proxy_icon.bin"
                "assets/wifi_icon.bin"
                "assets/settings_icon.bin"
    INCLUDE_DIRS "include" "assets"
    PRIV_REQUIRES uni_display_raw uni_audio uni_imu uni_wifi uni_hid_host uni_ttcounter_ble uni_radio uni_agent_log uni_agent_creds uni_proxy uni_diag_journal uni_recovery imu_service tt_counter_imu pay_ticket esp_timer esp_driver_gpio esp_driver_i2c fatfs sdmmc esp_driver_sdmmc esp_driver_sdspi esp_driver_spi nvs_flash log app_update esp_partition
)

target_link_options(${COMPONENT_LIB} INTERFACE "-Wl,--undefined=uni_fonts_brookesia")
