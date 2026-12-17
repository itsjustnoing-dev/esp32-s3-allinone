set(D "${CMAKE_CURRENT_LIST_DIR}/../../../doom/retro-go/prboom-go/main")
idf_component_register(SRCS "${D}/main.c" "${D}/start.c" "${D}/sf2player.c" INCLUDE_DIRS "${D}" REQUIRES prboom retro-go esp_partition esp_timer)
target_compile_options(${COMPONENT_LIB} PRIVATE -O2 -w -DRETRO_GO=1 -DRG_ALLINONE=1 -DRG_P4=1)
