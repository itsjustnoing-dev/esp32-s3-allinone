idf_component_register(
    SRCS "main.c" "lcd.c" "gfx.c" "input.c" "../../common/link.c" "../../common/syscfg.c" "../../common/p4.c" "../../common/devtest.c" "../../common/topbar.c" "../../common/transition.c" "../../common/png_out.c" "../../common/shot.c" "../../common/emoji.c" "../../common/emoji_names.c" "../../common/theme.c" "touch.c" "osparts.c" "../../common/appcat.c" "../../common/gameicons.c" "tests.c" "lock.c" "jokes.c" "retro.c" "wallpaper.c" "bgmusic.c" "../../../music/main/decoders.c" "../../games/main/mpu.c" "../../station/main/dht.c"
         "fonts/DejaVu12.c" "fonts/DejaVu15.c" "fonts/VeraBold14.c" "fonts/VeraBold11.c"
    INCLUDE_DIRS "." "../../common" "../../../music/main/lib"
)
# the Media Player decoders (background music) without the small built-in SoundFont
target_compile_definitions(${COMPONENT_LIB} PRIVATE NO_EMBEDDED_SOUNDFONT=1)
target_compile_options(${COMPONENT_LIB} PRIVATE -Wno-format-truncation)
