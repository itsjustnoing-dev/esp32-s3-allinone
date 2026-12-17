// WiFi for every program that needs it (home screen on the ESP32-P4, Weather, AI, Browser, Radio...).
//  - remembers the last 8 networks (NVS "wlan"), with their password
//  - connects by itself: first to the last network on its remembered channel (fast), otherwise it looks around and
//    takes the strongest network it knows. Lost the connection? It tries again by itself.
//  - sets the clock from the internet
#pragma once
#include <stdbool.h>
#include <stdint.h>
#include "sdkconfig.h"

typedef struct { char ssid[33]; int rssi; bool secure; uint8_t ch; } ap_t;
typedef enum { CONN_IDLE, CONN_BUSY, CONN_OK, CONN_WRONG_PASSWORD, CONN_NOT_FOUND, CONN_FAILED } conn_state_t;

void wlan_start(void);                      // returns at once, the rest happens in the background
void wlan_on_connect(void (*fn)(void));     // called (from the WiFi task) every time it gets online
bool net_ready(void);                       // WiFi is used in this program (and not switched off)
bool net_connected(void);
const char *net_ssid(void);
int net_rssi(void);
const char *net_ip(void);
int net_level(void);                        // 0 = not connected, 1..4 bars
int net_scan(ap_t *out, int max);           // blocks ~3 s, sorted strongest first
void net_connect(const char *ssid, const char *pass);
conn_state_t net_conn_state(void);
void net_forget(void);                      // forget the network it is connected to (or the last one)

int wifi_bars_of(int rssi);                 // signal in dBm -> 1..4 bars
bool wifi_known(const char *ssid, char *pass, int pass_len);   // the password of a known network
void wifi_remember(const char *ssid, const char *pass);        // new or changed: goes on top of the list
void wifi_unremember(const char *ssid);
int wifi_known_count(void);
const char *wifi_known_name(int i);         // 0 = the last used

// the 4 bars (20 x 16 pixels). level 0 = 4 grey bars with a red \ through them. busy = the bars light up one by one
void wifi_icon(int x, int y, int level, bool busy, uint16_t on, uint16_t off);
