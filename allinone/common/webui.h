// The device on your phone or computer: open http://<address of the device> in the same WiFi.
//  - the live screen: tap and swipe on it like on the real one
//  - the 16 keys of the keypad, and buttons that open an app
//  - the files on the SD card: send, download, delete (this was "PC Transfer")
// The first time it asks for a code of 4 digits that the device shows (Phone Remote on the home screen), so other
// people in the WiFi can't press your buttons or delete your files. The QR code has the code in it already.
#pragma once
#include <stdbool.h>
#include <stdint.h>

void webui_init(void);                    // once at the start: the page comes up as soon as there is WiFi (Settings)
const char *webui_code(void);             // "4821"
void webui_new_code(void);                // another code: every phone has to type it again
bool webui_running(void);
int webui_viewers(void);                  // how many seconds ago somebody looked (-1 = never)
void webui_frame(const uint16_t *fb, int w, int h);   // lcd_flush gives every new picture

typedef struct { bool busy; int64_t got, want, start_ms; int done, failed; char now[64], last[64]; } webui_up_t;
void webui_upload(webui_up_t *out);       // the file that is coming in now

// the program opens this app ("Radio", "Weather"...) or goes home (""). Called from the web server: only take note
void webui_open(const char *name);        // weak: goes to the home screen, which opens it
bool webui_wanted(char *name, int len);   // (home screen) the app that the web page asked for

// The tab "AI" of the page: only the program with the AI Chat has these (elsewhere the page offers to open it).
typedef struct { bool brain, busy; int files; uint32_t n; char *text; } webui_ai_t;    // free(text)
bool webui_ai_state(webui_ai_t *out);
bool webui_ai_file(const char *name, uint8_t *data, int len);      // true = it keeps the data
bool webui_ai_ask(const char *q);
