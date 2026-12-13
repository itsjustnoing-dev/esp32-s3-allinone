idf_component_register(SRCS "main.c" "../../../allinone/common/p4_pins.c" INCLUDE_DIRS "../../../allinone/common"
                       PRIV_REQUIRES esp_driver_gpio sdmmc esp_driver_sdmmc esp_timer app_update esp_adc esp_driver_uart esp_rom)
