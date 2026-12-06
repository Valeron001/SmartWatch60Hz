idf_component_register(
    SRCS "uni_imu.cpp"
    INCLUDE_DIRS "include"
    REQUIRES driver nvs_flash
    PRIV_REQUIRES waveshare__qmi8658 freertos log
)
