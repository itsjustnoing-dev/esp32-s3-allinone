#pragma once
#include <stdbool.h>
#include <stdint.h>

// Videos are made on the PC by convert_videos.ps1:
//   /sd/videos/NAME.mjpeg  (320x240 JPEG frames, 24 fps)
//   /sd/videos/NAME.mp3    (soundtrack)

#define VIDEO_FPS 24

typedef enum { VIDEO_DONE, VIDEO_EXIT_REQUESTED, VIDEO_NEXT } video_result_t;

int video_scan(void);
int video_count(void);
const char *video_name(int index);
video_result_t video_play(int index, int *volume, void (*volume_changed)(int));

// small pictures of the videos for the list (made on the side, 64x48, screen pixel format)
#define VIDEO_THUMB_W 64
#define VIDEO_THUMB_H 48
void video_thumbs_want(int first, int last);          // the videos on the screen now (last < first = none)
bool video_thumbs_changed(void);                      // true once after a new one is ready (redraw)
const uint16_t *video_thumb(int index, uint32_t *kb); // NULL = not ready (kb = the file size, once known)
int video_thumb_state(int index);                     // 0 not made yet, 1 ready, 2 none possible
