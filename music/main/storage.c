// microSD on its own SPI bus + settings saved in the chip's flash (NVS).
#include "storage.h"
#include "board.h"
#include "esp_vfs_fat.h"
#include "sdmmc_cmd.h"
#include "driver/sdspi_host.h"
#include "nvs_flash.h"
#include "nvs.h"
#include "esp_log.h"
#include "link.h"

static const char *TAG = "storage";

bool storage_mount_sd(void)
{
    // the SD card sits in the camera board now (talked to over the link wires)
#if CONFIG_IDF_TARGET_ESP32P4
    return link_sd(SD_MOUNT, 1200);
#else
    if (link_sd(SD_MOUNT, 1200)) { ESP_LOGI(TAG, "SD card: on the camera board"); return true; }
    spi_bus_config_t bus = {
        .mosi_io_num = PIN_SD_MOSI,
        .miso_io_num = PIN_SD_MISO,
        .sclk_io_num = PIN_SD_SCK,
        .quadwp_io_num = -1,
        .quadhd_io_num = -1,
        .max_transfer_sz = 16384,
    };
    if (spi_bus_initialize(SPI3_HOST, &bus, SPI_DMA_CH_AUTO) != ESP_OK)
        return false;
    gpio_set_pull_mode(PIN_SD_MISO, GPIO_PULLUP_ONLY);

    sdmmc_host_t host = SDSPI_HOST_DEFAULT();
    host.slot = SPI3_HOST;
    host.max_freq_khz = SDMMC_FREQ_DEFAULT; // 20 MHz
    sdspi_device_config_t slot = SDSPI_DEVICE_CONFIG_DEFAULT();
    slot.host_id = SPI3_HOST;
    slot.gpio_cs = PIN_SD_CS;

    esp_vfs_fat_mount_config_t mount = {
        .format_if_mount_failed = false,
        .max_files = 6,
        .allocation_unit_size = 0,
    };
    sdmmc_card_t *card;
    esp_err_t err = esp_vfs_fat_sdspi_mount(SD_MOUNT, &host, &slot, &mount, &card);
    if (err != ESP_OK)
    {
        ESP_LOGW(TAG, "SD mount failed (0x%x), retrying slower", err);
        host.max_freq_khz = SDMMC_FREQ_PROBING;
        err = esp_vfs_fat_sdspi_mount(SD_MOUNT, &host, &slot, &mount, &card);
    }
    if (err != ESP_OK)
    {
        ESP_LOGE(TAG, "SD mount failed (0x%x)", err);
        return false;
    }
    ESP_LOGI(TAG, "SD card mounted: %s, %llu MB", card->cid.name,
             ((unsigned long long)card->csd.capacity) * card->csd.sector_size / (1024 * 1024));
    return true;
#endif
}

void storage_settings_load(settings_t *s)
{
    if (nvs_flash_init() != ESP_OK)
    {
        nvs_flash_erase();
        nvs_flash_init();
    }
    nvs_handle_t h;
    if (nvs_open("player", NVS_READONLY, &h) != ESP_OK)
        return;
    int32_t v;
    uint8_t b;
    if (nvs_get_i32(h, "volume", &v) == ESP_OK) s->volume = v;
    if (nvs_get_u8(h, "loop", &b) == ESP_OK) s->loop = b;
    if (nvs_get_u8(h, "autoplay", &b) == ESP_OK) s->autoplay = b;
    if (nvs_get_u8(h, "shuffle", &b) == ESP_OK) s->shuffle = b;
    if (nvs_get_u8(h, "bluetooth", &b) == ESP_OK) s->bluetooth = b;
    if (nvs_get_u8(h, "eq", &b) == ESP_OK) s->eq = b;
    if (nvs_get_u8(h, "mono", &b) == ESP_OK) s->mono = b;
    if (nvs_get_u8(h, "hands", &b) == ESP_OK) s->hands = b;
    nvs_close(h);
}

void storage_settings_save(const settings_t *s)
{
    nvs_handle_t h;
    if (nvs_open("player", NVS_READWRITE, &h) != ESP_OK)
        return;
    nvs_set_i32(h, "volume", s->volume);
    nvs_set_u8(h, "loop", s->loop);
    nvs_set_u8(h, "autoplay", s->autoplay);
    nvs_set_u8(h, "shuffle", s->shuffle);
    nvs_set_u8(h, "bluetooth", s->bluetooth);
    nvs_set_u8(h, "eq", s->eq);
    nvs_set_u8(h, "mono", s->mono);
    nvs_set_u8(h, "hands", s->hands);
    nvs_commit(h);
    nvs_close(h);
}
