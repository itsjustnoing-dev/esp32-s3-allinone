# the web page of the device (live screen on a phone): only on the ESP32-P4
if(IDF_TARGET STREQUAL "esp32p4")
    set(ONLINE "../../common/wlan.c" "../../common/wlan_icon.c" "../../common/webui.c" "../../common/brain.c")
    set(PAGE "../../common/webui.html")
endif()
idf_component_register(
    SRCS "main.c" "common.c" "sfx.c" "lcd.c" "input.c"
         "game_blocks.c" "game_snake.c" "game_mines.c" "game_maze.c" "game_tictactoe.c" "game_chess.c" "game_reversi.c" "game_whack.c" "game_sudoku.c" "game_dice.c" "game_aivision.c" "game_bricks.c" "game_flashcards.c"
         "game_marble.c" "game_motion.c" "mpu.c" "game_shooter.c" "game_tiles.c" "game_memory.c" "game_fourrow.c"
         "touch.c" "ui.c" "game_paint.c" "game_drums.c" "synth.c" "game_melody.c" "game_piano.c" "game_calc.c" "game_notes.c" "game_sorcery.c"
         "fx.c" "game_reader.c" "game_world.c" "game_gems.c" "game_ragdoll.c" "game_camera.c" "help.c" "game_runner.c" "game_racer.c" "game_party.c" "game_pet.c" "game_fizz.c" "game_spin.c" "app_pixel.c" "app_codelab.c" "app_pylab.c" "app_datamusic.c" "app_booth.c" "app_mathmusic.c" "app_tools.c" "app_fun.c" "app_mic.c" "app_sand.c" "app_flight.c" "app_room.c" "app_beat.c" "app_keys.c" ${ONLINE} "../../station/main/dht.c" "../../common/appcat.c" "../../common/gameicons.c" "../../common/link.c" "../../common/syscfg.c" "../../common/p4.c" "../../common/p4_pins.c" "../../common/pad.c" "../../common/devtest.c" "../../common/topbar.c" "../../common/transition.c" "../../common/png_out.c" "../../common/shot.c" "../../common/emoji.c" "../../common/theme.c"
         "../../common/gfx.c" "../../common/fonts/ui_fonts.c"
    EMBED_TXTFILES ${PAGE}
    INCLUDE_DIRS "." "../../common"
)
target_compile_options(${COMPONENT_LIB} PRIVATE -Wno-format-truncation -Wno-parentheses)
