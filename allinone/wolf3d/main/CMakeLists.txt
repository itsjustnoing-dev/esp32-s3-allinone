file(GLOB WOLF_SRC "${CMAKE_CURRENT_SOURCE_DIR}/wolf/*.cpp")
idf_component_register(
    SRCS "port.c" "port_lcd.c" "mixer.c" ${WOLF_SRC}
         "../../bootmenu/main/gfx.c" "../../common/emoji.c" "../../common/link.c" "../../common/syscfg.c"
         "../../bootmenu/main/fonts/DejaVu12.c" "../../bootmenu/main/fonts/VeraBold14.c"
    INCLUDE_DIRS "." "sdl" "wolf" "../../bootmenu/main" "../../common"
)
# the old game code: no warnings as errors, C++ that older compilers allowed
target_compile_options(${COMPONENT_LIB} PRIVATE -Wno-error -O2
    $<$<COMPILE_LANGUAGE:CXX>:-fpermissive -w -Wno-narrowing>)
