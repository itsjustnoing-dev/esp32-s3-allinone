idf_component_register(
    SRCS "main.c" "lcd.c" "gfx.c" "input.c" "../../common/ir.c" "../../common/link.c" "../../common/syscfg.c" "../../common/devtest.c" "touch.c" "tests.c" "lock.c" "jokes.c" "../../games/main/mpu.c" "../../station/main/dht.c"
         "fonts/DejaVu12.c" "fonts/DejaVu15.c" "fonts/VeraBold14.c" "fonts/VeraBold11.c"
    INCLUDE_DIRS "." "../../common"
)
