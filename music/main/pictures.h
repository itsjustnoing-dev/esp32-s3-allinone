#pragma once
// Pictures: JPG / PNG / GIF (animated too) / BMP from /sd/pictures (and its sub folders).
//   pictures_browse() shows a grid of thumbnails, opens the viewer, runs slideshows.

typedef enum { PICS_BACK, PICS_EXIT } pics_result_t;

int pictures_scan(void);           // returns how many pictures were found
int pictures_count(void);
pics_result_t pictures_browse(void);
