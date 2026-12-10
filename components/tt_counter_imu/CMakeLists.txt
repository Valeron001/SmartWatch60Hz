idf_component_register(
    SRCS "mpu_manager.c" "qmi8658_wrapper.c" "tt_counter_game_params.c"
         "imu_port.c" "ble_api_port.c"
    INCLUDE_DIRS "include"
    PRIV_REQUIRES freertos driver nvs_flash imu_service waveshare__qmi8658 bt log esp_timer esp_app_format uni_ttcounter_ble
)
