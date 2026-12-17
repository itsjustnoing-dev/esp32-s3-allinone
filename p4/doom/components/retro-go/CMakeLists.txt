set(A "${CMAKE_CURRENT_LIST_DIR}/../../../../allinone")
set(C "${A}/common")
idf_component_register(
    SRCS "bridge.c" "${A}/games/main/lcd.c" "${A}/games/main/input.c" "${A}/games/main/touch.c" "${A}/games/main/mpu.c"
         "${C}/link.c" "${C}/syscfg.c" "${C}/p4.c" "${C}/p4_pins.c" "${C}/pad.c" "${C}/devtest.c" "${C}/topbar.c"
         "${C}/transition.c" "${C}/png_out.c" "${C}/shot.c" "${C}/emoji.c" "${C}/theme.c" "${C}/gfx.c" "${C}/fonts/ui_fonts.c"
    INCLUDE_DIRS "." "${A}/games/main" "${C}"
    REQUIRES driver esp_adc fatfs sdmmc nvs_flash esp_timer app_update esp_partition spi_flash esp_psram esp_driver_jpeg
)
target_compile_options(${COMPONENT_LIB} PRIVATE -Wno-format-truncation -Wno-parentheses)
set_source_files_properties("bridge.c" "${A}/games/main/lcd.c" PROPERTIES COMPILE_OPTIONS "-O2")
