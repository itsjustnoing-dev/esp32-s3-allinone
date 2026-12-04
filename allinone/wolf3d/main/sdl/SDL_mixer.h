// A tiny SDL_mixer for Wolfenstein 3D (see mixer.c): mono 16-bit sound effects, the music hook (AdLib),
// panning, 8 channels.
#ifndef SDL_MIXER_H_
#define SDL_MIXER_H_
#include "SDL.h"

#ifdef __cplusplus
extern "C" {
#endif

#define MIX_CHANNELS 8
#define MIX_DEFAULT_FREQUENCY SAMPLERATE
#define MIX_MAX_VOLUME 128

typedef struct Mix_Chunk {
    int allocated;
    Uint8 *abuf;     // mono signed 16-bit samples at SAMPLERATE
    Uint32 alen;     // bytes
    Uint8 volume;
} Mix_Chunk;

int Mix_OpenAudio(int frequency, Uint16 format, int channels, int chunksize);
void Mix_CloseAudio(void);
const char *Mix_GetError(void);
Mix_Chunk *Mix_LoadWAV_RW(SDL_RWops *src, int freesrc);
void Mix_FreeChunk(Mix_Chunk *chunk);
int Mix_PlayChannel(int channel, Mix_Chunk *chunk, int loops);
int Mix_HaltChannel(int channel);
int Mix_Playing(int channel);
int Mix_SetPanning(int channel, Uint8 left, Uint8 right);
void Mix_ChannelFinished(void (*channel_finished)(int channel));
void Mix_HookMusic(void (*mix_func)(void *udata, Uint8 *stream, int len), void *arg);
int Mix_ReserveChannels(int num);
int Mix_GroupChannels(int from, int to, int tag);
int Mix_GroupAvailable(int tag);
int Mix_GroupOldest(int tag);
int Mix_Volume(int channel, int volume);

#ifdef __cplusplus
}
#endif
#endif
