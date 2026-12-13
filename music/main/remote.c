// BLE remote using NimBLE: one service with an RX (write) and TX (notify) characteristic.
#include "remote.h"
#include "sdkconfig.h"
#if CONFIG_BT_ENABLED
#include <string.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/queue.h"
#include "esp_log.h"
#include "nimble/nimble_port.h"
#include "nimble/nimble_port_freertos.h"
#include "host/ble_hs.h"
#include "host/util/util.h"
#include "services/gap/ble_svc_gap.h"
#include "services/gatt/ble_svc_gatt.h"

static const char *TAG = "remote";
#define DEVICE_NAME "ESP32 Media Player"
#define CMD_LEN 64

// 6E400001-B5A3-F393-E0A9-E50E24DCCA9E (service), ...02 (RX, phone writes), ...03 (TX, we notify)
static const ble_uuid128_t svc_uuid = BLE_UUID128_INIT(0x9E, 0xCA, 0xDC, 0x24, 0x0E, 0xE5, 0xA9, 0xE0, 0x93, 0xF3, 0xA3, 0xB5, 0x01, 0x00, 0x40, 0x6E);
static const ble_uuid128_t rx_uuid = BLE_UUID128_INIT(0x9E, 0xCA, 0xDC, 0x24, 0x0E, 0xE5, 0xA9, 0xE0, 0x93, 0xF3, 0xA3, 0xB5, 0x02, 0x00, 0x40, 0x6E);
static const ble_uuid128_t tx_uuid = BLE_UUID128_INIT(0x9E, 0xCA, 0xDC, 0x24, 0x0E, 0xE5, 0xA9, 0xE0, 0x93, 0xF3, 0xA3, 0xB5, 0x03, 0x00, 0x40, 0x6E);

static bool running;
static volatile bool connected;
static volatile bool subscribed;
static uint16_t conn_handle = BLE_HS_CONN_HANDLE_NONE;
static uint16_t tx_handle;
static uint16_t mtu = 23;
static uint8_t own_addr_type;
static QueueHandle_t cmd_queue;
static char line_buf[CMD_LEN];
static int line_len;

static void advertise(void);

static int rx_access(uint16_t conn, uint16_t attr, struct ble_gatt_access_ctxt *ctxt, void *arg)
{
    if (ctxt->op != BLE_GATT_ACCESS_OP_WRITE_CHR)
        return 0;
    uint8_t data[128];
    uint16_t len = 0;
    ble_hs_mbuf_to_flat(ctxt->om, data, sizeof(data), &len);
    for (int i = 0; i < len; i++)
    {
        char c = data[i];
        if (c == '\n' || c == '\r')
        {
            if (line_len > 0)
            {
                line_buf[line_len] = 0;
                xQueueSend(cmd_queue, line_buf, 0);
                line_len = 0;
            }
        }
        else if (line_len < CMD_LEN - 1)
            line_buf[line_len++] = c;
    }
    return 0;
}

static int tx_access(uint16_t conn, uint16_t attr, struct ble_gatt_access_ctxt *ctxt, void *arg)
{
    return 0; // notify only
}

static const struct ble_gatt_svc_def services[] = {
    {
        .type = BLE_GATT_SVC_TYPE_PRIMARY,
        .uuid = &svc_uuid.u,
        .characteristics = (struct ble_gatt_chr_def[]){
            {.uuid = &rx_uuid.u, .access_cb = rx_access, .flags = BLE_GATT_CHR_F_WRITE | BLE_GATT_CHR_F_WRITE_NO_RSP},
            {.uuid = &tx_uuid.u, .access_cb = tx_access, .flags = BLE_GATT_CHR_F_NOTIFY, .val_handle = &tx_handle},
            {0},
        },
    },
    {0},
};

static int gap_event(struct ble_gap_event *event, void *arg)
{
    switch (event->type)
    {
    case BLE_GAP_EVENT_CONNECT:
        if (event->connect.status == 0)
        {
            conn_handle = event->connect.conn_handle;
            connected = true;
            ESP_LOGI(TAG, "Remote connected");
        }
        else
            advertise();
        break;
    case BLE_GAP_EVENT_DISCONNECT:
        connected = subscribed = false;
        conn_handle = BLE_HS_CONN_HANDLE_NONE;
        mtu = 23;
        ESP_LOGI(TAG, "Remote disconnected");
        if (running) advertise();
        break;
    case BLE_GAP_EVENT_ADV_COMPLETE:
        if (running && !connected) advertise();
        break;
    case BLE_GAP_EVENT_SUBSCRIBE:
        if (event->subscribe.attr_handle == tx_handle)
            subscribed = event->subscribe.cur_notify;
        break;
    case BLE_GAP_EVENT_MTU:
        mtu = event->mtu.value;
        break;
    }
    return 0;
}

static void advertise(void)
{
    struct ble_hs_adv_fields fields = {0};
    fields.flags = BLE_HS_ADV_F_DISC_GEN | BLE_HS_ADV_F_BREDR_UNSUP;
    fields.name = (uint8_t *)DEVICE_NAME;
    fields.name_len = strlen(DEVICE_NAME);
    fields.name_is_complete = 1;
    ble_gap_adv_set_fields(&fields);

    struct ble_hs_adv_fields rsp = {0};
    rsp.uuids128 = (ble_uuid128_t *)&svc_uuid;
    rsp.num_uuids128 = 1;
    rsp.uuids128_is_complete = 1;
    ble_gap_adv_rsp_set_fields(&rsp);

    struct ble_gap_adv_params params = {0};
    params.conn_mode = BLE_GAP_CONN_MODE_UND;
    params.disc_mode = BLE_GAP_DISC_MODE_GEN;
    int rc = ble_gap_adv_start(own_addr_type, NULL, BLE_HS_FOREVER, &params, gap_event, NULL);
    if (rc && rc != BLE_HS_EALREADY)
        ESP_LOGW(TAG, "advertise failed: %d", rc);
}

static void on_sync(void)
{
    ble_hs_util_ensure_addr(0);
    ble_hs_id_infer_auto(0, &own_addr_type);
    advertise();
    ESP_LOGI(TAG, "Bluetooth on, advertising as \"%s\"", DEVICE_NAME);
}

static void host_task(void *param)
{
    nimble_port_run();
    nimble_port_freertos_deinit();
}

void remote_start(void)
{
    if (running)
        return;
    if (!cmd_queue)
        cmd_queue = xQueueCreate(8, CMD_LEN);
    if (nimble_port_init() != ESP_OK)
    {
        ESP_LOGE(TAG, "Bluetooth init failed");
        return;
    }
    ble_hs_cfg.sync_cb = on_sync;
    ble_svc_gap_init();
    ble_svc_gatt_init();
    ble_gatts_count_cfg(services);
    ble_gatts_add_svcs(services);
    ble_svc_gap_device_name_set(DEVICE_NAME);
    running = true;
    nimble_port_freertos_init(host_task);
}

void remote_stop(void)
{
    if (!running)
        return;
    running = false;
    if (connected)
        ble_gap_terminate(conn_handle, BLE_ERR_REM_USER_CONN_TERM);
    ble_gap_adv_stop();
    vTaskDelay(pdMS_TO_TICKS(100));
    if (nimble_port_stop() == 0)
        nimble_port_deinit();
    connected = subscribed = false;
    ESP_LOGI(TAG, "Bluetooth off");
}

bool remote_is_on(void) { return running; }
bool remote_connected(void) { return running && connected; }

bool remote_get_command(char *out, int out_len)
{
    char tmp[CMD_LEN];
    if (!cmd_queue || !xQueueReceive(cmd_queue, tmp, 0))
        return false;
    strlcpy(out, tmp, out_len);
    return true;
}

void remote_send(const char *line)
{
    if (!running || !connected || !subscribed)
        return;
    int total = strlen(line);
    int chunk = mtu > 23 ? mtu - 3 : 20;
    if (chunk > 180) chunk = 180;
    for (int pos = 0; pos <= total; pos += chunk)
    {
        char part[192];
        int n = total + 1 - pos; // +1 for the newline at the end
        if (n > chunk) n = chunk;
        for (int i = 0; i < n; i++)
            part[i] = (pos + i < total) ? line[pos + i] : '\n';
        for (int attempt = 0; attempt < 20; attempt++)
        {
            struct os_mbuf *om = ble_hs_mbuf_from_flat(part, n);
            if (!om) { vTaskDelay(pdMS_TO_TICKS(5)); continue; }
            int rc = ble_gatts_notify_custom(conn_handle, tx_handle, om);
            if (rc == 0) break;
            if (rc != BLE_HS_ENOMEM) return; // disconnected or similar
            vTaskDelay(pdMS_TO_TICKS(5));
        }
    }
}
#else
// this board has no Bluetooth in its main chip: the phone remote does nothing
void remote_start(void) {}
void remote_stop(void) {}
bool remote_is_on(void) { return false; }
bool remote_connected(void) { return false; }
bool remote_get_command(char *out, int out_len) { return false; }
void remote_send(const char *line) {}
#endif
