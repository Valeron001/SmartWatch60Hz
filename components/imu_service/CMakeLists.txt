idf_component_register(
    SRCS "imu_service.c" "imu_service_port.cpp"
    INCLUDE_DIRS "." "include"
    PRIV_REQUIRES freertos nvs_flash waveshare__qmi8658 esp_timer log driver
)
