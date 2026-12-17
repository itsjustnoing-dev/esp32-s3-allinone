// Background music on the Boot Manager home screen (continues the Media Player's song). See bgmusic.c.
#pragma once
#include <stdbool.h>
void bgm_init(void);
bool bgm_resume(void);          // start the saved song (if one was playing); true = music plays
bool bgm_active(void);
bool bgm_paused(void);
const char *bgm_title(void);
void bgm_blip(void);            // a short tone, to hear the volume
void bgm_toggle(void);          // pause / play
void bgm_before_switch(void);   // save the place before another program starts
void bgm_lend_speaker(void);     // a test needs the speaker: the music waits (and frees it)
void bgm_take_back_speaker(void);
