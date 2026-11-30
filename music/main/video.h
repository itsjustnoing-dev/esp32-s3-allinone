#pragma once
#include <stdbool.h>

// Videos are made on the PC by convert_videos.ps1:
//   /sd/videos/NAME.mjpeg  (320x240 JPEG frames, 24 fps)
//   /sd/videos/NAME.mp3    (soundtrack)

#define VIDEO_FPS 24

typedef enum { VIDEO_DONE, VIDEO_EXIT_REQUESTED, VIDEO_NEXT } video_result_t;

int video_scan(void);
int video_count(void);
const char *video_name(int index);
video_result_t video_play(int index, int *volume, void (*volume_changed)(int));
