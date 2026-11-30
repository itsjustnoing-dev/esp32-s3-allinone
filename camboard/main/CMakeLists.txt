idf_component_register(SRCS "main.c" INCLUDE_DIRS "." "../../allinone/common"
                       REQUIRES fatfs sdmmc esp_driver_sdmmc esp_driver_spi esp_driver_gpio esp_driver_rmt vfs esp_timer)
