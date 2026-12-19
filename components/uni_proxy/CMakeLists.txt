idf_component_register(
    SRCS
        "uni_qr.c"
        "qrcodegen.c"
    INCLUDE_DIRS "include"
    PRIV_REQUIRES heap log
)
