// The "link": how the main ESP talks to the ESP32-S3-CAM board over 4 wires (+ GND).
//
//   main ESP (boss, SPI master)          ESP32-S3-CAM (helper, SPI slave)
//   GPIO 8   clock  ------------------>  GPIO 14
//   GPIO 15  boss -> helper (MOSI) --->  GPIO 21
//   GPIO 46  helper -> boss (MISO) <---  GPIO 47
//   GPIO 18  "I'm talking" (CS) ------>  GPIO 1
//   GND  ------------------------------  GND
//
// The newer main board (ESP32-P4-NANO, 2026-12) uses only 2 wires (a serial line at 3 Mbaud) and has its own SD slot:
//   P4 GPIO 2  ------------------------>  GPIO 21
//   P4 GPIO 3  <------------------------  GPIO 47
//   GND and 5V
// The camera board listens on both kinds of wires: which one it is gets found out by itself.
// Same messages; the answer is sent right away, no "poll" needed.
//
// Every message is a 16-byte header + up to 4096 bytes of data.
// The boss sends a request, then keeps asking ("poll") until the helper's answer with the same
// number (seq) comes back. A checksum (CRC32) throws away anything that got scrambled on the wires.
// This file is shared by both boards, so they always agree on the format.
#pragma once
#include <stdint.h>

#define LK_MAGIC_REQ   0xCA11      // boss -> helper
#define LK_MAGIC_RESP  0x5A7E      // helper -> boss
#define LK_HDR         16
#define LK_MAX_DATA    4096
#define LK_FRAME       (LK_HDR + LK_MAX_DATA)
#define LK_VERSION     1

typedef struct __attribute__((packed)) {
    uint16_t magic;
    uint8_t cmd;
    uint8_t status;       // answer: 0 = ok, otherwise an errno number (ENOENT ...)
    uint16_t seq;         // request number; the answer carries the same number
    uint16_t len;         // bytes of data after the header
    int32_t arg;          // command argument (handle, size, ...); the answer puts its result here
    uint32_t crc;         // CRC32 of header (with crc = 0) + data
} lk_hdr_t;

enum {
    LK_POLL = 0,          // "is my answer ready?"
    LK_PING,              // -> lk_info_t
    LK_RESET,             // the boss just restarted: close every open file
    // files on the helper's SD card (paths are like "/songs/a.mp3")
    LK_OPEN,              // data = int32 flags, int32 mode, path      -> arg = handle
    LK_CLOSE,             // arg = handle
    LK_READ,              // arg = handle, data = int32 bytes wanted   -> data
    LK_WRITE,             // arg = handle, data = bytes               -> arg = written
    LK_LSEEK,             // arg = handle, data = int32 offset, int32 whence -> arg = new position
    LK_FSTAT,             // arg = handle                              -> lk_stat_t
    LK_STAT,              // data = path                               -> lk_stat_t
    LK_OPENDIR,           // data = path                               -> arg = handle
    LK_READDIR,           // arg = handle -> data = entries: type byte (1 file, 2 folder) + name + 0; arg = count
    LK_CLOSEDIR,          // arg = handle
    LK_MKDIR,             // data = path
    LK_UNLINK,            // data = path
    LK_RMDIR,             // data = path
    LK_RENAME,            // data = old path + 0 + new path
    LK_FSYNC,             // arg = handle
    // camera
    LK_PHOTO,             // take a photo, save it in /pictures/camera -> data = its path (arg = lk_photo_size)
    LK_CAM_FRAME,         // copy the newest preview picture (320x240 JPEG) aside -> lk_frame_t
    LK_CAM_CHUNK,         // arg = offset -> up to 4096 bytes of that copied picture
    LK_CAM_SET,           // arg = LKC_..., data = int32 value
    LK_REC_START,         // data = lk_rec_start_t -> data = path of the new video
    LK_REC_STOP,          // -> lk_rec_t (what got recorded)
    LK_REC_STATUS,        // -> lk_rec_t
    LK_AI_SET,            // arg = LKA_... (what the AI looks for)
    LK_AI_RESULT,         // -> lk_ai_t (what it found in the newest picture)
    LK_PHOTO_RAM,         // arg = lk_photo_size: take a photo, keep it in memory -> lk_frame_t (then LK_CAM_CHUNK)
};

// camera settings (LK_CAM_SET)
enum {
    LKC_EFFECT = 0,       // 0 normal, 1 negative, 2 black & white, 3 red, 4 green, 5 blue, 6 old photo (sepia)
    LKC_BRIGHTNESS,       // -2 .. 2
    LKC_CONTRAST,         // -2 .. 2
    LKC_SATURATION,       // -2 .. 2
    LKC_MIRROR,           // 0 / 1
    LKC_FLIP,             // 0 / 1 (upside down)
    LKC_PHOTO_SIZE,       // lk_photo_size
    LKC_QUALITY,          // JPEG quality 6 (best) .. 30
    LKC_FLASH,            // the white light (RGB LED of the camera board): 0 off, 1 only for photos, 2 always on
};

// the AI on the camera board (ESP-DL): faces (with a mood guess) or hands (with the gesture)
enum { LKA_OFF = 0, LKA_FACE, LKA_HAND };
enum { LKM_NEUTRAL = 0, LKM_HAPPY, LKM_SURPRISED, LKM_LAUGH };   // face moods (a guess from the face points)
// hand gestures, in the order of the ESP-DL model
enum { LKG_ONE = 0, LKG_TWO, LKG_THREE, LKG_FOUR, LKG_FIVE, LKG_LIKE, LKG_OK, LKG_OTHER, LKG_CALL, LKG_DISLIKE, LKG_NONE };
#define LK_AI_MAX 4
typedef struct __attribute__((packed)) {
    int16_t x0, y0, x1, y1;   // the box, in the 320x240 preview picture
    int16_t kp[10];           // face: left eye, right eye, nose, mouth left, mouth right (x, y each)
    uint8_t score;            // 0..100: how sure it is that this is a face / hand
    uint8_t label;            // face: LKM_..., hand: LKG_...
    uint8_t label_score;      // 0..100
    uint8_t rsv;
} lk_ai_obj_t;
typedef struct __attribute__((packed)) {
    uint32_t number;          // which camera picture it looked at
    uint16_t ms;              // how long the thinking took
    uint8_t mode, count;
    lk_ai_obj_t obj[LK_AI_MAX];
} lk_ai_t;

// photo sizes
enum { LKP_HD = 0, LKP_SMALL, LKP_MEDIUM, LKP_FULL };   // 1600x1200 / 320x240 / 800x600 / 2048x1536

// recording modes
enum { LKR_NONE = 0, LKR_VIDEO, LKR_SLOWMO, LKR_TIMELAPSE };

typedef struct __attribute__((packed)) {
    uint32_t number;      // counts up with every new camera picture
    uint32_t size;        // bytes of the JPEG
    uint16_t w, h;
    uint16_t fps10;       // camera speed right now, x10
    uint16_t rsv;
} lk_frame_t;

typedef struct __attribute__((packed)) {
    int32_t mode;         // LKR_...
    int32_t interval_ms;  // time-lapse: one picture every ... ms
} lk_rec_start_t;

typedef struct __attribute__((packed)) {
    int32_t mode;         // LKR_NONE = not recording
    uint32_t frames;      // pictures written into the video
    uint32_t ms;          // how long it's been recording
    uint32_t bytes;
    char path[48];        // "/videos/VID_0003.mjpeg"
} lk_rec_t;

typedef struct __attribute__((packed)) {
    char name[16];        // "ESP32-S3-CAM"
    uint8_t version;      // LK_VERSION
    uint8_t sd_ok, cam_ok, rsv;
    uint32_t sd_total_mb, sd_free_mb;
    char cam_name[12];    // "OV3660"
    uint32_t uptime_s;
    uint32_t photos;      // photos taken since it started
} lk_info_t;

typedef struct __attribute__((packed)) {
    int32_t size;
    uint32_t mode;        // st_mode (S_IFDIR / S_IFREG ...)
    int32_t mtime;
} lk_stat_t;
