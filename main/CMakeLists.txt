idf_component_register(SRCS "main.cpp"
                    INCLUDE_DIRS "."
                    PRIV_REQUIRES app_update freertos log uni_agent_log uni_diag_journal uni_recovery uni_ui)
