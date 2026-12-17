# WiFi, the web page and the weather card: only on the ESP32-P4 (the old board has no room for it in this slot)
if(IDF_TARGET STREQUAL "esp32p4")
    set(ONLINE "online.c" "../../common/wlan.c" "../../common/wlan_icon.c" "../../common/webui.c" "../../station/main/icons.c")
    set(PAGE "../../common/webui.html")
endif()
idf_component_register(
    SRCS "main.c" "lcd.c" "input.c" "../../common/link.c" "../../common/syscfg.c" "../../common/p4.c" "../../common/p4_pins.c" "../../common/pad.c" "../../common/devtest.c" "../../common/topbar.c" "../../common/transition.c" "../../common/png_out.c" "../../common/shot.c" "../../common/emoji.c" "../../common/emoji_names.c" "../../common/theme.c" "touch.c" "osparts.c" "../../common/appcat.c" "../../common/gameicons.c" "tests.c" "quick.c" ${ONLINE} "lock.c" "jokes.c" "retro.c" "wallpaper.c" "bgmusic.c" "../../../music/main/decoders.c" "../../games/main/mpu.c" "../../station/main/dht.c"
         "../../common/gfx.c" "../../common/fonts/ui_fonts.c"
    EMBED_TXTFILES ${PAGE}
    INCLUDE_DIRS "." "../../common" "../../../music/main/lib"
)
# the Media Player decoders (background music) without the small built-in SoundFont
target_compile_definitions(${COMPONENT_LIB} PRIVATE NO_EMBEDDED_SOUNDFONT=1)
target_compile_options(${COMPONENT_LIB} PRIVATE -Wno-format-truncation)
if(IDF_TARGET STREQUAL "esp32p4")
    # the program is built small there; drawing and music stay fast
    set_source_files_properties("../../common/gfx.c" "wallpaper.c" "lcd.c" "bgmusic.c" "../../../music/main/decoders.c" "../../common/transition.c"
                                PROPERTIES COMPILE_OPTIONS "-O2")
endif()
