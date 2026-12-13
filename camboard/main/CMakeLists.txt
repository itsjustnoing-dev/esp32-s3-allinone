idf_component_register(SRCS "main.c" "ai.cpp" INCLUDE_DIRS "." "../../allinone/common"
                       REQUIRES fatfs sdmmc esp_driver_sdmmc esp_driver_spi esp_driver_gpio esp_driver_uart esp_driver_rmt vfs esp_timer
                                espressif__esp-dl espressif__human_face_detect espressif__hand_detect espressif__hand_gesture_recognition)
