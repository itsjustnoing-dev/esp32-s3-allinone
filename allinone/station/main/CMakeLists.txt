idf_component_register(
    SRCS "main.c" "pages.c" "fun.c" "sfx.c" "ai.c" "timer.c" "files.c" "browser.c" "terminal.c" "codevfs.c" "screens.c" "keyboard.c" "net.c" "dht.c" "config.c" "icons.c"
         "lcd.c" "gfx.c" "input.c" "../../common/ir.c" "../../common/link.c" "../../common/syscfg.c" "../../common/devtest.c" "../../common/topbar.c" "../../common/transition.c"
         "fonts/DejaVu12.c" "fonts/DejaVu15.c" "fonts/VeraBold14.c" "fonts/VeraBold11.c"
    INCLUDE_DIRS "." "../../common"
    EMBED_FILES "codepack.bin"
)
target_compile_options(${COMPONENT_LIB} PRIVATE -Wno-format-truncation -Wno-parentheses)
