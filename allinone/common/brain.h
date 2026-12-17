// The "AI Brain": a program on the computer (esp/brain) that does the heavy thinking: chat with pictures and files, and
// YOLO eyes for the camera. This is the device's side. The computer calls "who is there?" into the home network, we
// answer, and it connects to us. The first computer that does so is remembered, others are refused (until brain_forget).
#pragma once
#include <stdbool.h>
#include <stdint.h>

void brain_start(void);                      // returns at once; needs WiFi (wlan_start) some day
bool brain_online(void);
bool brain_chat(void);                       // online, and its chat works (LM Studio has its key)
const char *brain_pc(void);                  // the computer's name
const char *brain_model(void);               // the chat model it uses
bool brain_status(char *out, int len);       // what it is busy with ("Loading YOLO..."), "" = nothing
void brain_forget(void);                     // the next computer may connect
bool brain_refused(void);                    // another computer tried just now

// chat: json = {"system":"...","messages":[{"role":"user","content":"..."}]}. The files belong to the last question.
typedef struct { char name[64]; uint8_t *data; int len; } brain_file_t;
bool brain_ask(const char *json, const brain_file_t *files, int n);
int brain_answer(char **text);               // 0 = busy, 1 = ready, -1 = went wrong. *text: a copy of what there is so far (free() it)
void brain_cancel(void);

// eyes
enum { BK_THING, BK_PERSON, BK_HAND, BK_FACE, BK_TOOL };
#define BRAIN_MAX 20
typedef struct { int16_t x0, y0, x1, y1; uint8_t percent, kind; char name[40]; } brain_obj_t;
typedef struct { uint32_t num; int count, ms; brain_obj_t obj[BRAIN_MAX]; char text[152]; } brain_seen_t;
bool brain_look(const uint8_t *jpg, int len, uint32_t num);
bool brain_seen(brain_seen_t *out);          // true = there is a new one

// voice: 22050 Hz, 16 bit, mono. The caller must heap_caps_free(*pcm)
bool brain_say(const char *text);
int brain_voice(int16_t **pcm);              // the number of samples, 0 = nothing new
