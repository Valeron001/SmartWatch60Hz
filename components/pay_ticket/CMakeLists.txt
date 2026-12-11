idf_component_register(
    SRCS "pay_ticket.cpp"
    INCLUDE_DIRS "."
    PRIV_REQUIRES
        nvs_flash
        esp_hw_support
        log
    WHOLE_ARCHIVE
)
