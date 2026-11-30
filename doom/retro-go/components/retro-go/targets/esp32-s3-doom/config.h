// Custom target: ESP32-S3 N16R8 + ILI9341 + XPT2046 + HW-504 joystick + SD + ES7148
#define RG_TARGET_NAME             "ESP32-S3-DOOM"

// All-in-one device: shared settings (Boot Manager > Settings), our look, touch, link
#define RG_ALLINONE                 1

// ---------------------------------------------------------------------------
// Storage: the SD card in the ESP32-S3-CAM board, over the link wires (allinone/common/link.c).
// Without a camera board, an old SD module on the same pins (SPI3: 8/15/46/18) is tried.
// ---------------------------------------------------------------------------
#define RG_STORAGE_ROOT             "/sd"
#define RG_STORAGE_LINK             1
#define RG_STORAGE_SDSPI_HOST       SPI3_HOST
#define RG_STORAGE_SDSPI_SPEED      SDMMC_FREQ_DEFAULT

// ---------------------------------------------------------------------------
// Audio (ES7148 I2S DAC -> PAM8403 amp -> speaker)
// ---------------------------------------------------------------------------
#define RG_AUDIO_USE_INT_DAC        0
#define RG_AUDIO_USE_EXT_DAC        1

// ---------------------------------------------------------------------------
// Video (ILI9341 320x240)
// ---------------------------------------------------------------------------
#define RG_SCREEN_DRIVER            0   // 0 = ILI9341/ST7789
#define RG_SCREEN_HOST              SPI2_HOST
#define RG_SCREEN_SPEED             SPI_MASTER_FREQ_40M // 80M was tested: picture shakes/glitches on this screen
#define RG_SCREEN_BACKLIGHT         0   // LED pin is wired straight to 3V3 (always on)
#define RG_SCREEN_WIDTH             320
#define RG_SCREEN_HEIGHT            240
#define RG_SCREEN_ROTATE            0
#define RG_SCREEN_VISIBLE_AREA      {0, 0, 0, 0}
#define RG_SCREEN_SAFE_AREA         {0, 0, 0, 0}
// If the picture is mirrored/upside down, change the 0x36 value below:
//   0x68 = landscape, 0xA8 = landscape mirrored, 0x28 / 0xE8 = other landscape variants
#define RG_SCREEN_INIT()                                                                                         \
    ILI9341_CMD(0xCF, 0x00, 0xc3, 0x30);                                                                         \
    ILI9341_CMD(0xED, 0x64, 0x03, 0x12, 0x81);                                                                   \
    ILI9341_CMD(0xE8, 0x85, 0x00, 0x78);                                                                         \
    ILI9341_CMD(0xCB, 0x39, 0x2c, 0x00, 0x34, 0x02);                                                             \
    ILI9341_CMD(0xF7, 0x20);                                                                                     \
    ILI9341_CMD(0xEA, 0x00, 0x00);                                                                               \
    ILI9341_CMD(0xC0, 0x1B);                 /* Power control   //VRH[5:0] */                                    \
    ILI9341_CMD(0xC1, 0x12);                 /* Power control   //SAP[2:0];BT[3:0] */                            \
    ILI9341_CMD(0xC5, 0x32, 0x3C);           /* VCM control */                                                   \
    ILI9341_CMD(0xC7, 0x91);                 /* VCM control2 */                                                  \
    ILI9341_CMD(0x36, 0x68);                 /* Memory Access Control  (MX|MV|BGR) */                            \
    ILI9341_CMD(0xB1, 0x00, 0x10);           /* Frame Rate Control (1B=70, 1F=61, 10=119) */                     \
    ILI9341_CMD(0xB6, 0x0A, 0xA2);           /* Display Function Control */                                      \
    ILI9341_CMD(0xF6, 0x01, 0x30);                                                                               \
    ILI9341_CMD(0xF2, 0x00);                 /* 3Gamma Function Disable */                                       \
    ILI9341_CMD(0x26, 0x01);                 /* Gamma curve selected */                                          \
    ILI9341_CMD(0xE0, 0x0F, 0x31, 0x2B, 0x0C, 0x0E, 0x08, 0x4E, 0xF1, 0x37, 0x07, 0x10, 0x03, 0x0E, 0x09, 0x00); \
    ILI9341_CMD(0xE1, 0x00, 0x0E, 0x14, 0x03, 0x11, 0x07, 0x31, 0xC1, 0x48, 0x08, 0x0F, 0x0C, 0x31, 0x36, 0x0F);

// ---------------------------------------------------------------------------
// Input
// ---------------------------------------------------------------------------
// HW-504 joystick: VRx = GPIO1 (ADC1 ch0), VRy = GPIO2 (ADC1 ch1). Centre is ~2048.
// If a direction is reversed, swap the two number ranges on that axis.
#define RG_GAMEPAD_ADC_MAP {\
    {RG_KEY_UP,    ADC_UNIT_1, ADC_CHANNEL_1, ADC_ATTEN_DB_11, 0,    1000},\
    {RG_KEY_DOWN,  ADC_UNIT_1, ADC_CHANNEL_1, ADC_ATTEN_DB_11, 3100, 4096},\
    {RG_KEY_LEFT,  ADC_UNIT_1, ADC_CHANNEL_0, ADC_ATTEN_DB_11, 3100, 4096},\
    {RG_KEY_RIGHT, ADC_UNIT_1, ADC_CHANNEL_0, ADC_ATTEN_DB_11, 0,    1000},\
}
// Buttons (each one: GPIO -> button -> GND, internal pull-up)
//   GPIO3  = A      fire (DOOM) / OK
//   GPIO21 = X      joystick click: sprint (DOOM) / OK in menus
//   GPIO39 = Y      "A" button: use / open doors (DOOM) / OK in menus
//   GPIO40 = B      "B" button: next weapon (DOOM) / back in menus
//   GPIO41 = MENU   "START" button: DOOM game menu (hold = retro-go menu)
//   GPIO42 = SELECT "SELECT" button: automap
#define RG_GAMEPAD_GPIO_MAP {\
    {RG_KEY_A,      .num = GPIO_NUM_3,  .pullup = 1, .level = 0},\
    {RG_KEY_X,      .num = GPIO_NUM_21, .pullup = 1, .level = 0},\
    {RG_KEY_Y,      .num = GPIO_NUM_39, .pullup = 1, .level = 0},\
    {RG_KEY_B,      .num = GPIO_NUM_40, .pullup = 1, .level = 0},\
    {RG_KEY_MENU,   .num = GPIO_NUM_41, .pullup = 1, .level = 0},\
    {RG_KEY_SELECT, .num = GPIO_NUM_42, .pullup = 1, .level = 0},\
}

// XPT2046 touch screen (T_CS = GPIO16 on the screen's SPI bus). It uses the calibration made in
// Boot Manager > Settings > Calibrate touch. The pen-IRQ pin isn't used (GPIO17 = IR receiver now).
// In menus: tap an item. While playing, the screen is a 3x2 grid of touch buttons:
//   [ MENU (DOOM menu) ][ SELECT (map)  ][ B (next weapon) ]
//   [ Y (use / doors)  ][ A (fire)      ][ X (run)         ]
#define RG_TOUCH_XPT2046_HOST       SPI2_HOST
#define RG_TOUCH_XPT2046_CS         GPIO_NUM_16
#define RG_TOUCH_ZONES {\
    RG_KEY_MENU, RG_KEY_SELECT, RG_KEY_B,\
    RG_KEY_Y,    RG_KEY_A,      RG_KEY_X,\
}

// Battery (none)
#define RG_BATTERY_DRIVER           0

// ---------------------------------------------------------------------------
// Pins
// ---------------------------------------------------------------------------
// Shared SPI bus: SCK=12, MOSI=11, MISO=13
#define RG_GPIO_LCD_MISO            GPIO_NUM_13
#define RG_GPIO_LCD_MOSI            GPIO_NUM_11
#define RG_GPIO_LCD_CLK             GPIO_NUM_12
#define RG_GPIO_LCD_CS              GPIO_NUM_10
#define RG_GPIO_LCD_DC              GPIO_NUM_9
#define RG_GPIO_LCD_RST             GPIO_NUM_14

// microSD has its own SPI bus: SCK=8, MOSI=15, MISO=46
#define RG_GPIO_SDSPI_MISO          GPIO_NUM_46
#define RG_GPIO_SDSPI_MOSI          GPIO_NUM_15
#define RG_GPIO_SDSPI_CLK           GPIO_NUM_8
#define RG_GPIO_SDSPI_CS            GPIO_NUM_18

// External I2S DAC (ES7148)
#define RG_GPIO_SND_I2S_MCK         GPIO_NUM_7
#define RG_GPIO_SND_I2S_BCK         GPIO_NUM_4
#define RG_GPIO_SND_I2S_WS          GPIO_NUM_5
#define RG_GPIO_SND_I2S_DATA        GPIO_NUM_6

// All-in-one device: Boot Manager lives in the "factory" partition.
// Every power-on goes to the Boot Manager; GPIO3 + joystick click held 1 s returns there.
#define RG_APP_FACTORY              "factory"
// "Quit" and leaving DOOM go straight back to the Boot Manager (our own DOOM start screen
// replaces the retro-go launcher)
#define RG_APP_LAUNCHER             "factory"
#define RG_BOOTMENU_COMBO
// retro-go's own "Recovery mode" (any button held while DOOM starts, e.g. right after a crash)
// is off: the Boot Manager has its own rescue (A + B at power-on, or GPIO3 5x)
#define RG_RECOVERY_BTN             RG_KEY_NONE
