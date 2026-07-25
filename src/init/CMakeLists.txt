idf_component_register(
    SRCS "src/init.cpp"
    INCLUDE_DIRS "include"
    REQUIRES bsp task
    PRIV_REQUIRES freertos heap log
)
