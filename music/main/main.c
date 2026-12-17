// ESP32-S3 Media Player - music (MP3 / WAV / MIDI), videos and a Bluetooth remote.
#include "syscfg.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_log.h"
#include "esp_ota_ops.h"
#include "esp_partition.h"
#include "board.h"
#include "lcd.h"
#include "gfx.h"
#include "input.h"
#include "topbar.h"
#include "nvs_flash.h"
#include "storage.h"
#include "library.h"
#include "audio.h"
#include "video.h"
#include "pictures.h"
#include "ui.h"

#ifdef VIDEO_TEST
void vt_cb(int v) {}
#endif
void app_main(void)
{
    // Next power-on goes to the Boot Manager again (it lives in the "factory" slot)
    const esp_partition_t *bm = esp_partition_find_first(ESP_PARTITION_TYPE_APP, ESP_PARTITION_SUBTYPE_APP_FACTORY, NULL);
    if (bm && esp_ota_get_boot_partition() != bm)
        esp_ota_set_boot_partition(bm);

    nvs_flash_init();
    topbar_init();
    lcd_init();
    gfx_clear(HEX(0x091321));
    gfx_text_center(SCREEN_W / 2, 100, "MEDIA PLAYER", &font_bold, HEX(0x39D6C2));
    gfx_text_center(SCREEN_W / 2, 124, "Reading SD card...", &font_small, HEX(0x91A9C2));
    lcd_flush();

    input_init();
    bool sd_ok = storage_mount_sd();
    if (sd_ok)
    {
        library_scan();
        video_scan();
        pictures_scan();
    }

    audio_init(sys_volume());                 // (the volume of the whole device)
    ui_init(sd_ok);
#ifdef VIDEO_TEST
    { static int vol = 60; extern void vt_cb(int); for (int i = 0; i < video_count(); i++) ESP_LOGI("VT", "video %d: %s", i, video_name(i)); video_play(VIDEO_TEST_INDEX, &vol, vt_cb); }
#endif

    while (1)
    {
        ui_handle(input_poll());
        ui_tick();
        vTaskDelay(pdMS_TO_TICKS(10));
    }
}
