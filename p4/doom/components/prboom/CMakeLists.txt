set(D "${CMAKE_CURRENT_LIST_DIR}/../../../../doom/retro-go/prboom-go/components/prboom")
file(GLOB SRC "${D}/*.c")
idf_component_register(SRCS ${SRC} INCLUDE_DIRS "${D}" REQUIRES retro-go)
target_compile_options(${COMPONENT_LIB} PRIVATE -O2 -w -DRETRO_GO=1 -DRG_ALLINONE=1 -DRG_P4=1 -DHAVE_CONFIG_H)
