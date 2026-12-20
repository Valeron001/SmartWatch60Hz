idf_component_register(
    SRCS "uni_radio.cpp"
    INCLUDE_DIRS "include"
    PRIV_REQUIRES uni_wifi uni_agent_log freertos log
)
