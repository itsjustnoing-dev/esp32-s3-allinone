// The screen for Wolfenstein 3D (ILI9341, 320x240).
// The game draws a 320x200 picture with 256 colors. SDL_Flip hands a copy of it (+ the colors) to a task on
// the other CPU core, which turns it into screen colors 16 rows at a time and sends it with DMA, while the
// game already draws the next picture. Rows 0-19 and 220-239 stay black.
// lcd_framebuffer() / lcd_flush() are for the normal drawing code (gfx.c): the "files missing" screen.
#include "lcd.h"
#include "board.h"
#include "port_lcd.h"
#include <string.h>
#include "driver/spi_master.h"
#include "driver/gpio.h"
#include "esp_heap_caps.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/semphr.h"

#define CHUNK_ROWS 16
#define CHUNK_PIXELS (SCREEN_W * CHUNK_ROWS)
#define GAME_W 320
#define GAME_H 200
#define GAME_Y ((SCREEN_H - GAME_H) / 2)

static spi_device_handle_t dev;
int lcd_w = SCREEN_W, lcd_h = SCREEN_H;
static uint16_t *fb;              // for gfx.c (PSRAM)
static uint16_t *dma_buf[2];
static uint8_t *frame;            // the game picture waiting to be sent
static uint16_t frame_pal[256];   // its colors (screen format)
static uint16_t pal[256];         // the colors right now
static SemaphoreHandle_t frame_ready, frame_free, bus;

static void IRAM_ATTR pre_cb(spi_transaction_t *t) { gpio_set_level(PIN_LCD_DC, (int)t->user); }

static void cmd(uint8_t c, const uint8_t *data, int len)
{
    spi_transaction_t t = {.length = 8, .tx_buffer = &c, .user = (void *)0};
    spi_device_polling_transmit(dev, &t);
    if (len > 0)
    {
        spi_transaction_t d = {.length = len * 8, .tx_buffer = data, .user = (void *)1};
        spi_device_polling_transmit(dev, &d);
    }
}
#define CMD(c, ...) do { const uint8_t _d[] = {0, ##__VA_ARGS__}; cmd(c, _d + 1, sizeof(_d) - 1); } while (0)

static void window(int y0, int y1)
{
    int x1 = SCREEN_W - 1, yb = y1 - 1;
    CMD(0x2A, 0, 0, x1 >> 8, x1 & 0xFF);
    CMD(0x2B, y0 >> 8, y0 & 0xFF, yb >> 8, yb & 0xFF);
    CMD(0x2C);
}

// send rows of 16-bit pixels, or (src8 != NULL) of 8-bit pixels through the color table
static void send_rows(const uint16_t *src16, const uint8_t *src8, const uint16_t *colors, int y0, int y1)
{
    window(y0, y1);
    static spi_transaction_t trans[2];
    int pending = 0, which = 0;
    for (int y = y0; y < y1; y += CHUNK_ROWS)
    {
        int rows = (y1 - y < CHUNK_ROWS) ? (y1 - y) : CHUNK_ROWS;
        if (pending == 2)
        {
            spi_transaction_t *done;
            spi_device_get_trans_result(dev, &done, portMAX_DELAY);
            pending--;
        }
        int n = rows * SCREEN_W;
        uint16_t *d = dma_buf[which];
        if (src8)
        {
            const uint8_t *s = src8 + (y - y0) * GAME_W;
            for (int i = 0; i < n; i++) d[i] = colors[s[i]];
        }
        else memcpy(d, src16 + y * SCREEN_W, n * 2);
        trans[which] = (spi_transaction_t){.length = n * 16, .tx_buffer = d, .user = (void *)1};
        spi_device_queue_trans(dev, &trans[which], portMAX_DELAY);
        pending++;
        which ^= 1;
    }
    while (pending--)
    {
        spi_transaction_t *done;
        spi_device_get_trans_result(dev, &done, portMAX_DELAY);
    }
}

static void lcd_task(void *arg)
{
    while (1)
    {
        xSemaphoreTake(frame_ready, portMAX_DELAY);
        xSemaphoreTake(bus, portMAX_DELAY);
        send_rows(NULL, frame, frame_pal, GAME_Y, GAME_Y + GAME_H);
        xSemaphoreGive(bus);
        xSemaphoreGive(frame_free);
    }
}

void lcd_init(void)
{
    gpio_set_direction(PIN_TOUCH_CS, GPIO_MODE_OUTPUT);   // the touch chip stays quiet
    gpio_set_level(PIN_TOUCH_CS, 1);
    gpio_set_direction(PIN_LCD_DC, GPIO_MODE_OUTPUT);
    gpio_set_direction(PIN_LCD_RST, GPIO_MODE_OUTPUT);
    spi_bus_config_t buscfg = {
        .sclk_io_num = PIN_LCD_SCK, .mosi_io_num = PIN_LCD_MOSI, .miso_io_num = PIN_LCD_MISO,
        .quadwp_io_num = -1, .quadhd_io_num = -1, .max_transfer_sz = CHUNK_PIXELS * 2,
    };
    ESP_ERROR_CHECK(spi_bus_initialize(SPI2_HOST, &buscfg, SPI_DMA_CH_AUTO));
    spi_device_interface_config_t devcfg = {
        .clock_speed_hz = LCD_SPI_HZ, .mode = 0, .spics_io_num = PIN_LCD_CS, .queue_size = 4,
        .pre_cb = pre_cb, .flags = SPI_DEVICE_NO_DUMMY,
    };
    ESP_ERROR_CHECK(spi_bus_add_device(SPI2_HOST, &devcfg, &dev));
    fb = heap_caps_calloc(SCREEN_W * SCREEN_H, 2, MALLOC_CAP_SPIRAM);
    for (int i = 0; i < 2; i++) dma_buf[i] = heap_caps_malloc(CHUNK_PIXELS * 2, MALLOC_CAP_DMA | MALLOC_CAP_INTERNAL);
    frame = heap_caps_malloc(GAME_W * GAME_H, MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
    if (!frame) frame = heap_caps_malloc(GAME_W * GAME_H, MALLOC_CAP_SPIRAM);
    frame_ready = xSemaphoreCreateBinary();
    frame_free = xSemaphoreCreateBinary();
    bus = xSemaphoreCreateMutex();
    xSemaphoreGive(frame_free);

    gpio_set_level(PIN_LCD_RST, 0);
    vTaskDelay(pdMS_TO_TICKS(20));
    gpio_set_level(PIN_LCD_RST, 1);
    vTaskDelay(pdMS_TO_TICKS(120));
    CMD(0x01);
    vTaskDelay(pdMS_TO_TICKS(120));
    CMD(0x3A, 0x55);
    CMD(0xCF, 0x00, 0xc3, 0x30);
    CMD(0xED, 0x64, 0x03, 0x12, 0x81);
    CMD(0xE8, 0x85, 0x00, 0x78);
    CMD(0xCB, 0x39, 0x2c, 0x00, 0x34, 0x02);
    CMD(0xF7, 0x20);
    CMD(0xEA, 0x00, 0x00);
    CMD(0xC0, 0x1B);
    CMD(0xC1, 0x12);
    CMD(0xC5, 0x32, 0x3C);
    CMD(0xC7, 0x91);
    CMD(0x36, LCD_MADCTL);
    CMD(0xB1, 0x00, 0x10);
    CMD(0xB6, 0x0A, 0xA2);
    CMD(0xF6, 0x01, 0x30);
    CMD(0xF2, 0x00);
    CMD(0x26, 0x01);
    CMD(0xE0, 0x0F, 0x31, 0x2B, 0x0C, 0x0E, 0x08, 0x4E, 0xF1, 0x37, 0x07, 0x10, 0x03, 0x0E, 0x09, 0x00);
    CMD(0xE1, 0x00, 0x0E, 0x14, 0x03, 0x11, 0x07, 0x31, 0xC1, 0x48, 0x08, 0x0F, 0x0C, 0x31, 0x36, 0x0F);
    CMD(0x11);
    vTaskDelay(pdMS_TO_TICKS(120));
    lcd_flush();   // black
    CMD(0x29);
    xTaskCreatePinnedToCore(lcd_task, "wolf_lcd", 3072, NULL, 5, NULL, 1);
}

void lcd_set_color(int i, uint8_t r, uint8_t g, uint8_t b) { pal[i & 255] = RGB(r, g, b); }

void lcd_show_frame(const uint8_t *pixels, int pitch)
{
    xSemaphoreTake(frame_free, portMAX_DELAY);   // the last picture is out
    if (pitch == GAME_W) memcpy(frame, pixels, GAME_W * GAME_H);
    else for (int y = 0; y < GAME_H; y++) memcpy(frame + y * GAME_W, pixels + y * pitch, GAME_W);
    memcpy(frame_pal, pal, sizeof(pal));
    xSemaphoreGive(frame_ready);
}

uint16_t *lcd_framebuffer(void) { return fb; }

void lcd_flush_rows(int y0, int y1)
{
    if (y0 < 0) y0 = 0;
    if (y1 > SCREEN_H) y1 = SCREEN_H;
    if (y1 <= y0) return;
    xSemaphoreTake(bus, portMAX_DELAY);
    send_rows(fb, NULL, NULL, y0, y1);
    xSemaphoreGive(bus);
}

void lcd_flush(void) { lcd_flush_rows(0, SCREEN_H); }

void lcd_clear_black(void)
{
    memset(fb, 0, SCREEN_W * SCREEN_H * 2);
    lcd_flush();
}

int lcd_width(void) { return lcd_w; }
int lcd_height(void) { return lcd_h; }
int lcd_rotation(void) { return 0; }
void lcd_set_rotation(int r) { (void)r; }
