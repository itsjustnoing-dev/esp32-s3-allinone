// The ESP32-P4-NANO's own parts. See p4.h / board_p4.h. (Empty in builds for the old ESP32-S3 board.)
#include "sdkconfig.h"
#if CONFIG_IDF_TARGET_ESP32P4
#include "p4.h"
#include "board_p4.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "driver/sdmmc_host.h"
#include "sd_pwr_ctrl_by_on_chip_ldo.h"
#include "esp_vfs_fat.h"
#include "sdmmc_cmd.h"
#include "esp_log.h"
#include "esp_heap_caps.h"

static const char *TAG = "p4";
static sd_pwr_ctrl_handle_t sd_power;
static i2c_master_bus_handle_t bus;
static i2c_master_dev_handle_t codec;
static sdmmc_card_t *card;

void p4_board_init(void)
{
    static bool done;
    if (done) return;
    done = true;
    // LDO 4 = power of the SD card AND of the pins GPIO39..48 (buttons C, MENU, MODE)
    sd_pwr_ctrl_ldo_config_t lc = {.ldo_chan_id = 4};
    if (sd_pwr_ctrl_new_on_chip_ldo(&lc, &sd_power) == ESP_OK) sd_pwr_ctrl_set_io_voltage(sd_power, 3300);
    else ESP_LOGE(TAG, "SD power failed");
    gpio_config_t c = {.pin_bit_mask = 1ULL << GPIO_NUM_45, .mode = GPIO_MODE_OUTPUT};
    gpio_config(&c);
    // the card gets a fresh start (a card that was stopped halfway a command can stay stuck after a restart)
    gpio_set_level(GPIO_NUM_45, 1);
    vTaskDelay(pdMS_TO_TICKS(60));
    gpio_set_level(GPIO_NUM_45, 0);      // low = the SD card gets power
    vTaskDelay(pdMS_TO_TICKS(20));
}

i2c_master_bus_handle_t p4_i2c(void)
{
    if (bus) return bus;
    i2c_master_bus_config_t bc = {
        .i2c_port = I2C_NUM_0, .sda_io_num = PIN_MPU_SDA, .scl_io_num = PIN_MPU_SCL,
        .clk_source = I2C_CLK_SRC_DEFAULT, .glitch_ignore_cnt = 7, .flags.enable_internal_pullup = true,
    };
    if (i2c_new_master_bus(&bc, &bus) != ESP_OK) bus = NULL;
    return bus;
}

// ------------------------------------------------------------------ SD card

// The SD driver sets these pins to the strongest signal. On this board that is too much: reading works, but every
// write fails with a CRC error (the sharp edges bounce back on the short wires). One step weaker: 0 errors at 40 MHz.
static void sd_pins_calm(void)
{
    for (int g = GPIO_NUM_39; g <= GPIO_NUM_44; g++) gpio_set_drive_capability(g, GPIO_DRIVE_CAP_2);
}

bool p4_sd_mount(const char *mount)
{
    if (card) return true;
    p4_board_init();
    sdmmc_host_t host = SDMMC_HOST_DEFAULT();
    host.slot = SDMMC_HOST_SLOT_0;       // (slot 1 belongs to the WiFi chip)
    host.max_freq_khz = SDMMC_FREQ_HIGHSPEED;
    host.pwr_ctrl_handle = sd_power;
    sdmmc_slot_config_t slot = SDMMC_SLOT_CONFIG_DEFAULT();
    slot.width = 4;
    slot.d4 = slot.d5 = slot.d6 = slot.d7 = GPIO_NUM_NC;   // (46..48 are our buttons)
    slot.flags |= SDMMC_SLOT_FLAG_INTERNAL_PULLUP;
    // never format: the card's files are the user's
    esp_vfs_fat_sdmmc_mount_config_t mc = {.format_if_mount_failed = false, .max_files = 12, .allocation_unit_size = 16 * 1024};
    esp_err_t e = esp_vfs_fat_sdmmc_mount(mount, &host, &slot, &mc, &card);
    if (e != ESP_OK)
    {
        host.max_freq_khz = SDMMC_FREQ_DEFAULT;
        e = esp_vfs_fat_sdmmc_mount(mount, &host, &slot, &mc, &card);
    }
    sd_pins_calm();
    if (e != ESP_OK) { card = NULL; ESP_LOGW(TAG, "SD card: %s", esp_err_to_name(e)); return false; }
    // The driver reads through a small piece of the fast memory. Without this it looks for a new piece at every read,
    // and when the fast memory is full for a moment the read fails (a video without sound). FatFs lets one task at a
    // time use the card, so one fixed piece is enough.
    card->host.dma_aligned_buffer = heap_caps_aligned_alloc(128, 16 * 1024, MALLOC_CAP_INTERNAL | MALLOC_CAP_DMA);
    ESP_LOGI(TAG, "SD card: %s, %d kHz, %d wires", card->cid.name, card->real_freq_khz, 1 << card->log_bus_width);
    return true;
}

bool p4_sd_ok(void) { return card && sdmmc_get_status(card) == ESP_OK; }

void p4_sd_info(uint32_t *total_mb, uint32_t *free_mb)
{
    uint64_t t = 0, f = 0;
    if (card) esp_vfs_fat_info(SD_MOUNT, &t, &f);
    if (total_mb) *total_mb = t >> 20;
    if (free_mb) *free_mb = f >> 20;
}

// ------------------------------------------------------------------ sound chip (ES8311)

static esp_err_t wr(uint8_t reg, uint8_t val)
{
    uint8_t b[2] = {reg, val};
    return i2c_master_transmit(codec, b, 2, 50);
}

bool p4_codec_found(void) { return p4_i2c() && i2c_master_probe(bus, 0x18, 50) == ESP_OK; }

bool p4_codec_start(void)
{
    if (!p4_i2c()) return false;
    if (!codec)
    {
        i2c_device_config_t dc = {.dev_addr_length = I2C_ADDR_BIT_LEN_7, .device_address = 0x18, .scl_speed_hz = 100000};
        if (i2c_master_bus_add_device(bus, &dc, &codec) != ESP_OK) { codec = NULL; return false; }
    }
    if (wr(0x00, 0x1F) != ESP_OK) { ESP_LOGE(TAG, "no answer from the ES8311 sound chip"); return false; }
    vTaskDelay(pdMS_TO_TICKS(20));
    static const uint8_t setup[][2] = {
        {0x00, 0x00}, {0x00, 0x80},             // reset off, power on, the ESP makes the clocks
        {0x01, 0x3F},                           // all clocks on, from the MCLK pin
        // MCLK = 256 x the sample rate (every program here does that), so these fit every sample rate
        {0x02, 0x00}, {0x03, 0x10}, {0x04, 0x10}, {0x05, 0x00}, {0x06, 0x03}, {0x07, 0x00}, {0x08, 0xFF},
        {0x09, 0x0C}, {0x0A, 0x0C},             // I2S, 16 bit
        {0x0D, 0x01}, {0x0E, 0x02}, {0x12, 0x00}, {0x13, 0x10},   // analog parts + speaker output on
        {0x1C, 0x6A}, {0x37, 0x08},             // no equalizer in the chip
        {0x14, 0x1A}, {0x16, 0x03}, {0x17, 0xC8},   // microphone: analog, +18 dB
        {0x31, 0x00}, {0x32, 0xBF},             // not muted, volume 0 dB
    };
    for (int i = 0; i < (int)(sizeof(setup) / 2); i++)
        if (wr(setup[i][0], setup[i][1]) != ESP_OK) return false;
    gpio_config_t c = {.pin_bit_mask = 1ULL << PIN_AMP_ON, .mode = GPIO_MODE_OUTPUT};
    gpio_config(&c);
    gpio_set_level(PIN_AMP_ON, 1);
    ESP_LOGI(TAG, "sound chip ready");
    return true;
}
#endif
