idf_component_register(
    SRCS "main.c" "pages.c" "fun.c" "sfx.c" "ai.c" "timer.c" "files.c" "browser.c" "webimg.c" "logo.c" "terminal.c" "calendar.c" "upload.c" "codevfs.c" "screens.c" "keyboard.c" "net.c" "dht.c" "config.c" "icons.c"
         "lcd.c" "input.c" "touch.c" "radio.c" "world.c" "money.c" "flags.c" "../../common/wlan.c" "../../common/wlan_icon.c" "../../common/webui.c" "../../common/brain.c" "../../common/link.c" "../../common/syscfg.c" "../../common/p4.c" "../../common/p4_pins.c" "../../common/pad.c" "../../common/devtest.c" "../../common/topbar.c" "../../common/transition.c" "../../common/png_out.c" "../../common/shot.c" "../../common/emoji.c" "../../common/theme.c"
         "../../../music/main/lib/pngle/pngle.c" "../../../music/main/lib/pngle/miniz.c" "../../../music/main/lib/gifdec/gifdec.c"
         "../../common/gfx.c" "../../common/fonts/ui_fonts.c"
    EMBED_TXTFILES "../../common/webui.html"
    INCLUDE_DIRS "." "../../common" "../../../music/main/lib"
)
target_compile_options(${COMPONENT_LIB} PRIVATE -Wno-format-truncation -Wno-parentheses -Wno-maybe-uninitialized)
