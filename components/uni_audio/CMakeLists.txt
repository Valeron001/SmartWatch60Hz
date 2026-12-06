idf_component_register(
    SRCS "uni_audio.cpp"
    INCLUDE_DIRS "include"
    REQUIRES driver esp_codec_dev
    PRIV_REQUIRES esp_driver_i2s esp_driver_gpio freertos log
)
