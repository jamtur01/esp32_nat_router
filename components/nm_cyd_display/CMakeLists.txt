if(IDF_TARGET STREQUAL "esp32c5")
    set(NM_CYD_SRCS "nm_cyd_display.c")
    set(NM_CYD_REQUIRES
        esp_driver_gpio
        esp_driver_spi
        esp_lcd
        esp_netif
        esp_wifi
        freertos
        log
        lwip)
else()
    set(NM_CYD_SRCS "")
    set(NM_CYD_REQUIRES "")
endif()

idf_component_register(
    SRCS ${NM_CYD_SRCS}
    INCLUDE_DIRS "include" "../../include"
    PRIV_INCLUDE_DIRS "../oled_display"
    PRIV_REQUIRES ${NM_CYD_REQUIRES})

if(NM_CYD_SRCS)
    target_compile_options(${COMPONENT_LIB} PRIVATE -Os)
endif()
