idf_component_register(
    SRCS "main.c" "lcd.c" "input.c" "touch.c" "../../allinone/common/link.c" "../../allinone/common/syscfg.c" "../../allinone/common/p4.c" "../../allinone/common/p4_pins.c" "../../allinone/common/pad.c" "../../allinone/common/devtest.c" "../../allinone/common/topbar.c" "../../allinone/common/transition.c" "../../allinone/common/png_out.c" "../../allinone/common/shot.c" "../../allinone/common/emoji.c" "../../allinone/common/theme.c" "storage.c" "enhance.c" "library.c" "audio.c" "stretch.c" "decoders.c" "ui.c" "remote.c" "video.c" "mp4.c" "pictures.c"
         "lib/pngle/pngle.c" "lib/pngle/miniz.c" "lib/gifdec/gifdec.c"
         "../../allinone/common/gfx.c" "../../allinone/common/fonts/ui_fonts.c"
    INCLUDE_DIRS "." "lib" "../../allinone/common"
    EMBED_FILES "soundfont.sf2"
)
# Third-party single-header libraries produce a few harmless warnings
target_compile_options(${COMPONENT_LIB} PRIVATE -Wno-unused-function -Wno-unused-variable -Wno-maybe-uninitialized -Wno-format-truncation)
