// ILI9341 driver: a full framebuffer in PSRAM, streamed over SPI with DMA.
#include "lcd.h"
#include "topbar.h"
#include "devtest.h"
#include "syscfg.h"
#include "board.h"
#include <string.h>
#include "driver/spi_master.h"
#include "driver/gpio.h"
#include "esp_heap_caps.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#define CHUNK_ROWS 16
#define CHUNK_PIXELS (SCREEN_W * CHUNK_ROWS)

static spi_device_handle_t dev;
int lcd_w = SCREEN_W, lcd_h = SCREEN_H;   // 320 x 240, or 240 x 320 when the screen stands tall
static int rotation;
static uint16_t *fb;        // main UI framebuffer
static uint16_t *target;    // where gfx draws / lcd_flush sends (normally fb)
static uint16_t *dma_buf[2];

static void IRAM_ATTR pre_cb(spi_transaction_t *t)
{
    gpio_set_level(PIN_LCD_DC, (int)t->user);
}

static void cmd(uint8_t c, const uint8_t *data, int len)
{
    spi_transaction_t t = {.length = 8, .tx_buffer = &c, .user = (void *)0};
    spi_device_transmit(dev, &t);
    if (len > 0)
    {
        spi_transaction_t d = {.length = len * 8, .tx_buffer = data, .user = (void *)1};
        spi_device_transmit(dev, &d);
    }
}
#define CMD(c, ...) do { const uint8_t _d[] = {0, ##__VA_ARGS__}; cmd(c, _d + 1, sizeof(_d) - 1); } while (0)

void lcd_init(void)
{
    // Keep the touch controller deselected so it never talks on the shared bus
    gpio_set_direction(PIN_TOUCH_CS, GPIO_MODE_OUTPUT);
    gpio_set_level(PIN_TOUCH_CS, 1);
    gpio_set_direction(PIN_LCD_DC, GPIO_MODE_OUTPUT);
    gpio_set_direction(PIN_LCD_RST, GPIO_MODE_OUTPUT);

    spi_bus_config_t bus = {
        .sclk_io_num = PIN_LCD_SCK,
        .mosi_io_num = PIN_LCD_MOSI,
        .miso_io_num = PIN_LCD_MISO,
        .quadwp_io_num = -1,
        .quadhd_io_num = -1,
        .max_transfer_sz = CHUNK_PIXELS * 2,
    };
    ESP_ERROR_CHECK(spi_bus_initialize(SPI2_HOST, &bus, SPI_DMA_CH_AUTO));
    spi_device_interface_config_t devcfg = {
        .clock_speed_hz = LCD_SPI_HZ,
        .mode = 0,
        .spics_io_num = PIN_LCD_CS,
        .queue_size = 4,
        .pre_cb = pre_cb,
        .flags = SPI_DEVICE_NO_DUMMY,
    };
    ESP_ERROR_CHECK(spi_bus_add_device(SPI2_HOST, &devcfg, &dev));

    fb = heap_caps_aligned_calloc(16, SCREEN_W * SCREEN_H, 2, MALLOC_CAP_SPIRAM);
    target = fb;
    for (int i = 0; i < 2; i++)
        dma_buf[i] = heap_caps_malloc(CHUNK_PIXELS * 2, MALLOC_CAP_DMA | MALLOC_CAP_INTERNAL);

    gpio_set_level(PIN_LCD_RST, 0);
    vTaskDelay(pdMS_TO_TICKS(20));
    gpio_set_level(PIN_LCD_RST, 1);
    vTaskDelay(pdMS_TO_TICKS(120));

    CMD(0x01); // software reset
    vTaskDelay(pdMS_TO_TICKS(120));
    CMD(0x3A, 0x55); // 16-bit color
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
    CMD(0x36, sys_madctl(0));
    CMD(0xB1, 0x00, 0x10);
    CMD(0xB6, 0x0A, 0xA2);
    CMD(0xF6, 0x01, 0x30);
    CMD(0xF2, 0x00);
    CMD(0x26, 0x01);
    CMD(0xE0, 0x0F, 0x31, 0x2B, 0x0C, 0x0E, 0x08, 0x4E, 0xF1, 0x37, 0x07, 0x10, 0x03, 0x0E, 0x09, 0x00);
    CMD(0xE1, 0x00, 0x0E, 0x14, 0x03, 0x11, 0x07, 0x31, 0xC1, 0x48, 0x08, 0x0F, 0x0C, 0x31, 0x36, 0x0F);
    CMD(0x11); // sleep out
    vTaskDelay(pdMS_TO_TICKS(120));
    lcd_flush(); // clear to black before turning on
    CMD(0x29); // display on
    sys_backlight();
}

uint16_t *lcd_framebuffer(void)
{
    return target;
}

void lcd_set_target(uint16_t *buf)
{
    target = buf ? buf : fb;
}

static void push_rows(const uint16_t *src, int y0, int y1);

void lcd_flush_rows(int y0, int y1)
{
    push_rows(target, y0, y1);
}

void lcd_push(const uint16_t *buf)
{
    push_rows(buf, 0, lcd_h);
}

static void push_rows(const uint16_t *src, int y0, int y1)
{
    if (y0 < 0) y0 = 0;
    if (y1 > lcd_h) y1 = lcd_h;
    if (y1 <= y0) return;

    int x1 = lcd_w - 1, yb = y1 - 1;
    CMD(0x2A, 0, 0, x1 >> 8, x1 & 0xFF);
    CMD(0x2B, y0 >> 8, y0 & 0xFF, yb >> 8, yb & 0xFF);
    CMD(0x2C);

    static spi_transaction_t trans[2];
    int pending = 0, which = 0;
    for (int y = y0; y < y1; y += CHUNK_ROWS)
    {
        int rows = (y1 - y < CHUNK_ROWS) ? (y1 - y) : CHUNK_ROWS;
        if (pending == 2) // wait for the buffer we're about to reuse
        {
            spi_transaction_t *done;
            spi_device_get_trans_result(dev, &done, portMAX_DELAY);
            pending--;
        }
        memcpy(dma_buf[which], src + y * lcd_w, rows * lcd_w * 2);
        trans[which] = (spi_transaction_t){
            .length = rows * lcd_w * 16,
            .tx_buffer = dma_buf[which],
            .user = (void *)1,
        };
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

int lcd_width(void) { return lcd_w; }
int lcd_height(void) { return lcd_h; }
int lcd_rotation(void) { return rotation; }

// 0 = normal (wide), 1 = standing tall (turned one way), 2 = standing tall (turned the other way)
void lcd_set_rotation(int r)
{
    if (r < 0 || r > 2) r = 0;
    rotation = r;
    lcd_w = r ? SCREEN_H : SCREEN_W;
    lcd_h = r ? SCREEN_W : SCREEN_H;
    CMD(0x36, sys_madctl(r));
    devtest_set_screen(fb, lcd_w, lcd_h, true);
}

extern void webui_frame(const uint16_t *fb, int w, int h) __attribute__((weak));   // common/webui.c
void lcd_flush(void)
{
    bool bar = topbar_overlay_begin();   // the top bar (timer / clock / music) goes on top for this picture
    if (webui_frame) webui_frame(fb, lcd_width(), lcd_height());
    lcd_flush_rows(0, lcd_h);
    if (bar) topbar_overlay_end();
}
