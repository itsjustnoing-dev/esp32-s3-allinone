/*
 * This file is part of doom-ng-odroid-go.
 * Copyright (c) 2019 ducalex.
 *
 * This program is free software: you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation, version 3.
 *
 * This program is distributed in the hope that it will be useful, but
 * WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE. See the GNU
 * General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with this program. If not, see <http://www.gnu.org/licenses/>.
*/

#include <sys/dirent.h>
#include <sys/unistd.h>
#include <sys/time.h>
#include <sys/stat.h>
#include <string.h>
#include <errno.h>
#include <doomtype.h>
#include <doomstat.h>
#include <doomdef.h>
#include <d_main.h>
#include <g_game.h>
#include <i_system.h>
#include <i_video.h>
#include <i_sound.h>
#include <i_main.h>
#include <m_argv.h>
#include <m_fixed.h>
#include <m_misc.h>
#include <r_draw.h>
#include <r_fps.h>
#include <s_sound.h>
#include <st_stuff.h>
#include <mus2mid.h>
#include <midifile.h>
#include <oplplayer.h>
#include <rg_system.h>
#include "start.h"
#include "sf2player.h"
#ifdef RG_ALLINONE
#include "syscfg.h"
#endif
#ifdef ESP_PLATFORM
#include <esp_heap_caps.h>
#endif

#define AUDIO_SAMPLE_RATE 22050

#define AUDIO_BUFFER_LENGTH (AUDIO_SAMPLE_RATE / TICRATE + 1)
#define NUM_MIX_CHANNELS 8

static rg_surface_t *update;
static rg_app_t *app;

static const char *doom_argv[10];

// Expected variables by doom
int snd_card = 1, mus_card = 1;
int snd_samplerate = AUDIO_SAMPLE_RATE;
int current_palette = 0;

typedef struct {
    uint16_t unused1;
    uint16_t samplerate;
    uint16_t length;
    uint16_t unused2;
    byte samples[];
} doom_sfx_t;

typedef struct {
    const doom_sfx_t *sfx;
    size_t pos;
    float factor;
    int starttic;
    float last;   // what this channel added to the last sample
    float tail;   // a sound that was cut off fades out from here (instead of a "pop")
} channel_t;

static channel_t channels[NUM_MIX_CHANNELS];
static const doom_sfx_t *sfx[NUMSFX];
static rg_audio_sample_t mixbuffer[AUDIO_BUFFER_LENGTH];
static const music_player_t *music_player = &opl_synth_player;
static bool musicPlaying = false;

// TO DO: Detect when menu is open so we can send better keys.

static const struct {int mask; int *key;} keymap[] = {
    {RG_KEY_UP, &key_up},
    {RG_KEY_DOWN, &key_down},
    {RG_KEY_LEFT, &key_left},
    {RG_KEY_RIGHT, &key_right},
    {RG_KEY_A, &key_fire},          // GPIO3 button: fire (OK in menus)
    {RG_KEY_A, &key_enter},
    {RG_KEY_X, &key_speed},         // joystick click: sprint while held (OK in menus, see handle_buttons)
    {RG_KEY_Y, &key_use},           // A button: use / open doors (OK in menus)
    {RG_KEY_Y, &key_enter},
    {RG_KEY_B, &key_backspace},     // B button: back in menus (next weapon in game, see handle_buttons)
    {RG_KEY_MENU, &key_escape},     // START button: DOOM menu
    {RG_KEY_SELECT, &key_map},      // SELECT button: automap
    {RG_KEY_OPTION, &key_map},
    {RG_KEY_START, &key_use},
#ifdef RG_P4
    {RG_KEY_L, &key_strafeleft},    // keypad 1 and 3: step aside
    {RG_KEY_R, &key_straferight},
#endif
};

static const char *SETTING_GAMMA = "Gamma";


static rg_gui_event_t gamma_update_cb(rg_gui_option_t *option, rg_gui_event_t event)
{
    int gamma = usegamma;
    int max = 9;

    if (event == RG_DIALOG_PREV)
        gamma = gamma > 0 ? gamma - 1 : max;

    if (event == RG_DIALOG_NEXT)
        gamma = gamma < max ? gamma + 1 : 0;

    if (gamma != usegamma)
    {
        usegamma = gamma;
        rg_settings_set_number(NS_APP, SETTING_GAMMA, gamma);
        I_SetPalette(current_palette);
        return RG_DIALOG_REDRAW;
    }

    sprintf(option->value, "%d/%d", gamma, max);

    return RG_DIALOG_VOID;
}


void I_StartFrame(void)
{
    //
}

void I_UpdateNoBlit(void)
{
    //
}

void I_FinishUpdate(void)
{
    rg_display_submit(update, 0);
    rg_display_sync(true); // Wait for update->buffer to be released
}

bool I_StartDisplay(void)
{
    return true;
}

void I_EndDisplay(void)
{
    //
}

void I_SetPalette(int pal)
{
    uint16_t *palette = V_BuildPalette(pal, 16);
    for (int i = 0; i < 256; i++)
        update->palette[i] = palette[i] << 8 | palette[i] >> 8;
    Z_Free(palette);
    current_palette = pal;
}

void I_InitGraphics(void)
{
    // set first three to standard values
    for (int i = 0; i < 3; i++)
    {
        screens[i].width = SCREENWIDTH;
        screens[i].height = SCREENHEIGHT;
        screens[i].byte_pitch = SCREENWIDTH;
    }

    // Main screen uses internal ram for speed
    screens[0].data = update->data;
    screens[0].not_on_heap = true;

    // statusbar
    screens[4].width = SCREENWIDTH;
    screens[4].height = (ST_SCALED_HEIGHT + 1);
    screens[4].byte_pitch = SCREENWIDTH;
}

int I_GetTimeMS(void)
{
    return rg_system_timer() / 1000;
}

int I_GetTime(void)
{
    return I_GetTimeMS() * TICRATE * realtic_clock_rate / 100000;
}

void I_uSleep(unsigned long usecs)
{
    rg_usleep(usecs);
}

void I_SafeExit(int rc)
{
    rg_system_exit();
}

const char *I_DoomExeDir(void)
{
    return RG_BASE_PATH_ROMS "/doom";
}

void I_UpdateSoundParams(int handle, int volume, int seperation, int pitch)
{
}

int I_StartSound(int sfxid, int channel, int vol, int sep, int pitch, int priority)
{
    int oldest = gametic;
    int slot = 0;

    // Unknown sound
    if (!sfx[sfxid])
        return -1;

    // These sound are played only once at a time. Stop any running ones.
    if (sfxid == sfx_sawup || sfxid == sfx_sawidl || sfxid == sfx_sawful
        || sfxid == sfx_sawhit || sfxid == sfx_stnmov || sfxid == sfx_pistol)
    {
        for (int i = 0; i < NUM_MIX_CHANNELS; i++)
        {
            if (channels[i].sfx == sfx[sfxid])
                channels[i].sfx = NULL;
        }
    }

    // Find available channel or steal the oldest
    for (int i = 0; i < NUM_MIX_CHANNELS; i++)
    {
        if (channels[i].sfx == NULL)
        {
            slot = i;
            break;
        }
        else if (channels[i].starttic < oldest)
        {
            slot = i;
            oldest = channels[i].starttic;
        }
    }

    channel_t *chan = &channels[slot];
    if (chan->sfx) chan->tail += chan->last;   // the old sound in this slot fades out, no hard cut
    chan->last = 0;
    chan->sfx = sfx[sfxid];
    chan->factor = (float)chan->sfx->samplerate / snd_samplerate;
    chan->pos = 0;

    return slot;
}

void I_StopSound(int handle)
{
    if (handle < NUM_MIX_CHANNELS)
        channels[handle].sfx = NULL;
}

bool I_SoundIsPlaying(int handle)
{
    // return (handle < NUM_MIX_CHANNELS && channels[handle].sfx);
    return false;
}

bool I_AnySoundStillPlaying(void)
{
    for (int i = 0; i < NUM_MIX_CHANNELS; i++)
        if (channels[i].sfx)
            return true;
    return false;
}

static void soundTask(void *arg)
{
    while (1)
    {
        bool haveMusic = snd_MusicVolume > 0 && musicPlaying;
        bool haveSFX = snd_SfxVolume > 0 && I_AnySoundStillPlaying();

        // "ducking": while sound effects play (gunshots, monsters, doors) the music gets quieter, fast,
        // and comes back slowly afterwards. 1.0 = full music, DUCK_LOW = during sound effects.
        #define DUCK_LOW 0.45f
        #define DUCK_DOWN 0.004f    // ~10 ms to get quiet
        #define DUCK_UP 0.00025f    // ~0.2 s to come back
        static float duck = 1.0f;

        if (haveMusic)
        {
            music_player->render(mixbuffer, AUDIO_BUFFER_LENGTH);
            if (!haveSFX && duck < 0.999f)
            {
                // no sound effects any more: let the music come back up smoothly
                int16_t *p = (int16_t *)mixbuffer;
                for (int i = 0; i < AUDIO_BUFFER_LENGTH; i++, p += 2)
                {
                    duck += (1.0f - duck) * DUCK_UP;
                    p[0] = (int16_t)(p[0] * duck);
                    p[1] = (int16_t)(p[1] * duck);
                }
            }
        }

        if (haveSFX)
        {
            // Mix: music (quieter while effects play) + all sound effects ADDED together, then a soft limiter.
            // (The old mixer skipped every sample with value 0 - the loudest low point of 8-bit sound - and
            // divided by the number of sounds playing, so the volume jumped: both made clicks/crackles.)
            const float sfx_gain = snd_SfxVolume / 15.0f * 160.0f;   // 8-bit (-128..127) -> 16-bit, not too loud
            int16_t *audioBuffer = (int16_t *)mixbuffer;
            int16_t *audioBufferEnd = audioBuffer + AUDIO_BUFFER_LENGTH * 2;
            while (audioBuffer < audioBufferEnd)
            {
                float sfx = 0;
                int playing = 0;

                for (int i = 0; i < NUM_MIX_CHANNELS; i++)
                {
                    channel_t *chan = &channels[i];
                    if (chan->tail > 0.5f || chan->tail < -0.5f) { sfx += chan->tail; chan->tail *= 0.94f; }
                    else chan->tail = 0;
                    if (!chan->sfx)
                        continue;
                    // the effects are stored at a lower rate: blend between two samples (smooth, no stairs)
                    size_t p = chan->pos++;
                    float fp = p * chan->factor;
                    size_t i0 = (size_t)fp;
                    if (i0 + 1 >= chan->sfx->length)
                    {
                        chan->sfx = NULL;
                        chan->last = 0;
                        continue;
                    }
                    float s0 = chan->sfx->samples[i0], s1 = chan->sfx->samples[i0 + 1];
                    float v = (s0 + (s1 - s0) * (fp - i0)) - 128.0f;
                    // a tiny fade in (first ~3 ms) and fade out (last ~3 ms): no click at the start and the end
                    float left = (chan->sfx->length - 1 - fp) / chan->factor;
                    if (p < 64) v *= p / 64.0f;
                    if (left < 64) v *= left / 64.0f;
                    chan->last = v;
                    sfx += v;
                    playing++;
                }

                float out = sfx * sfx_gain;
                if (haveMusic)
                {
                    float target = playing > 0 ? DUCK_LOW : 1.0f;
                    duck += (target - duck) * (target < duck ? DUCK_DOWN : DUCK_UP);
                    out += *audioBuffer * duck;
                }

                // soft limiter: loud peaks are squeezed gently instead of cut off (cut off = crackle)
                float mag = out < 0 ? -out : out;
                if (mag > 22000.0f)
                {
                    mag = 22000.0f + (mag - 22000.0f) * 0.25f;
                    if (mag > 32767.0f) mag = 32767.0f;
                    out = out < 0 ? -mag : mag;
                }

                *audioBuffer++ = (int16_t)out;
                *audioBuffer++ = (int16_t)out;
            }
        }

        if (!haveMusic && !haveSFX)
        {
            memset(mixbuffer, 0, sizeof(mixbuffer));
        }

        rg_audio_submit(mixbuffer, AUDIO_BUFFER_LENGTH);
    }
}

void I_InitSound(void)
{
    for (int i = 1; i < NUMSFX; i++)
    {
        if (S_sfx[i].lumpnum != -1)
            sfx[i] = W_CacheLumpNum(S_sfx[i].lumpnum);
    }

    // music: the General MIDI SoundFont (real instruments, like the Media Player), or the old OPL (FM) sound
    music_player = &sf2_player;
    if (!music_player->init(snd_samplerate))
    {
        music_player = &opl_synth_player;
        music_player->init(snd_samplerate);
    }
    RG_LOGI("music = %s", music_player->name());
    music_player->setvolume(snd_MusicVolume);

    // above the screen task (6, same core): when the whole screen is redrawn (the "melt" when a level
    // starts) the sound ran out of samples and crackled
    rg_task_create("doom_sound", &soundTask, NULL, 4096, RG_TASK_PRIORITY_7, 1);
}

void I_ShutdownSound(void)
{
    music_player->shutdown();
}

void I_PlaySong(int handle, int looping)
{
    music_player->play((void *)handle, looping);
    musicPlaying = true;
}

void I_PauseSong(int handle)
{
    music_player->pause();
    musicPlaying = false;
}

void I_ResumeSong(int handle)
{
    music_player->resume();
    musicPlaying = true;
}

void I_StopSong(int handle)
{
    music_player->stop();
    musicPlaying = false;
}

void I_UnRegisterSong(int handle)
{
    music_player->unregistersong((void *)handle);
}

int I_RegisterSong(const void *data, size_t len)
{
    uint8_t *mid = NULL;
    size_t midlen;
    int handle = 0;

    extern bool sf2_next_is_mus;   // sf2player.c: only converted MUS music needs the speed fix
    if (mus2mid(data, len, &mid, &midlen, 64) == 0)
    {
        sf2_next_is_mus = true;
        handle = (int)music_player->registersong(mid, midlen);
    }
    else
    {
        sf2_next_is_mus = false;   // a real MIDI song (many mods): normal speed
        handle = (int)music_player->registersong(data, len);
    }

    free(mid);

    return handle;
}

void I_SetMusicVolume(int volume)
{
    music_player->setvolume(volume);
}

// ---------------------------------------------------------------------------
// Joystick click (X) without a touchscreen:
//   In game:  tap = next weapon, hold = use / open doors, double-tap = DOOM menu
//   In menus: tap = enter, hold = back
// ---------------------------------------------------------------------------
static void post_key(int type, int key)
{
    event_t ev = {0};
    ev.type = type;
    ev.data1 = key;
    D_PostEvent(&ev);
}

static int pending_up_key = 0; // keys tapped for one tic, released on the next one

static void tap_key(int key)
{
    post_key(ev_keydown, key);
    pending_up_key = key;
}

static void cycle_weapon(void)
{
    if (gamestate != GS_LEVEL || !playeringame[consoleplayer])
        return;
    player_t *p = &players[consoleplayer];
    static const struct { weapontype_t w; int *key; } order[] = {
        {wp_fist, &key_weapon1}, {wp_chainsaw, &key_weapon8}, {wp_pistol, &key_weapon2},
        {wp_shotgun, &key_weapon3}, {wp_supershotgun, &key_weapon9}, {wp_chaingun, &key_weapon4},
        {wp_missile, &key_weapon5}, {wp_plasma, &key_weapon6}, {wp_bfg, &key_weapon7},
    };
    const int n = sizeof(order) / sizeof(order[0]);
    weapontype_t cur = p->pendingweapon != wp_nochange ? p->pendingweapon : p->readyweapon;
    int ci = 0;
    for (int i = 0; i < n; i++)
        if (order[i].w == cur) ci = i;
    for (int step = 1; step < n; step++)
    {
        int i = (ci + step) % n;
        if (p->weaponowned[order[i].w] && !(order[i].w == wp_supershotgun && gamemode != commercial))
        {
            tap_key(*order[i].key);
            return;
        }
    }
}

// Extra button jobs that aren't a plain key:
//   joystick click in menus = OK (in game it's sprint via the keymap)
//   B in game = next weapon (in menus it's back via the keymap)
static void handle_buttons(uint32_t pressed)
{
    if (pending_up_key)
    {
        post_key(ev_keyup, pending_up_key);
        pending_up_key = 0;
    }
    bool in_menu = menuactive || gamestate != GS_LEVEL;

    if ((pressed & RG_KEY_X) && in_menu)
        tap_key(key_enter);
    else if ((pressed & RG_KEY_B) && !in_menu)
        cycle_weapon();
}

void I_StartTic(void)
{
    static int64_t last_time = 0;
    static int32_t prev_joystick = 0x0000;
    static int32_t rg_menu_delay = 0;
    uint32_t joystick = rg_input_read_gamepad();

    // Volume: hold SELECT and push the joystick up (louder) or down (quieter).
    // SELECT alone still opens the map - when you let go of it.
    {
        static uint32_t prev_raw;
        static bool vol_used;
        static char vol_msg[24];
        uint32_t raw = joystick, pressed = raw & ~prev_raw;
        if (raw & RG_KEY_SELECT)
        {
            if (pressed & (RG_KEY_UP | RG_KEY_DOWN))
            {
                int v = rg_audio_get_volume() + ((pressed & RG_KEY_UP) ? 10 : -10);
                v = v < 0 ? 0 : v > 100 ? 100 : v;
                rg_audio_set_volume(v);
                snprintf(vol_msg, sizeof(vol_msg), "Volume %d%%", v);
                if (gamestate == GS_LEVEL && playeringame[consoleplayer])
                    players[consoleplayer].message = vol_msg;
                vol_used = true;
            }
            joystick &= ~(RG_KEY_SELECT | RG_KEY_UP | RG_KEY_DOWN);   // DOOM doesn't see these
        }
        else if (prev_raw & RG_KEY_SELECT)
        {
            if (!vol_used)
                tap_key(key_map);   // a short SELECT = the map, like before
            vol_used = false;
        }
        prev_raw = raw;
    }

    uint32_t changed = prev_joystick ^ joystick;
    event_t event = {0};

    // Long press on menu will open retro-go's menu if needed, instead of DOOM's.
    // This is still needed to quit (DOOM 2) and for the debug menu. We'll unify that mess soon...
    if (joystick & (RG_KEY_MENU|RG_KEY_OPTION))
    {
        if (joystick & RG_KEY_OPTION)
        {
            Z_FreeTags(PU_CACHE, PU_CACHE); // At this point the heap is usually full. Let's reclaim some!
            rg_gui_options_menu();
            changed = 0;
        }
        else if (rg_menu_delay++ == TICRATE / 2)
        {
            Z_FreeTags(PU_CACHE, PU_CACHE); // At this point the heap is usually full. Let's reclaim some!
            rg_gui_game_menu();
        }
        realtic_clock_rate = app->speed * 100;
        R_InitInterpolation();
    }
    else
    {
        rg_menu_delay = 0;
    }

    if (changed)
    {
        for (int i = 0; i < RG_COUNT(keymap); i++)
        {
            if (changed & keymap[i].mask)
            {
                event.type = (joystick & keymap[i].mask) ? ev_keydown : ev_keyup;
                event.data1 = *keymap[i].key;
                D_PostEvent(&event);
            }
        }
    }

    handle_buttons(changed & joystick);

    rg_system_tick(rg_system_timer() - last_time);
    last_time = rg_system_timer();
    prev_joystick = joystick;
}

void I_Init(void)
{
    snd_channels = NUM_MIX_CHANNELS;
    snd_samplerate = AUDIO_SAMPLE_RATE;
    snd_MusicVolume = 15;
    snd_SfxVolume = 15;
    usegamma = rg_settings_get_number(NS_APP, SETTING_GAMMA, 0);
    autorun = 0; // walk normally, hold the joystick click to sprint
}

static bool screenshot_handler(const char *filename, int width, int height)
{
    Z_FreeTags(PU_CACHE, PU_CACHE); // At this point the heap is usually full. Let's reclaim some!
	return rg_surface_save_image_file(update, filename, width, height);
}

static bool save_state_handler(const char *filename)
{
    rg_gui_alert("Not implemented", "Please use the in-game menu");
    return false;
}

static bool load_state_handler(const char *filename)
{
    rg_gui_alert("Not implemented", "Please use the in-game menu");
    return false;
}

static bool reset_handler(bool hard)
{
    return false;
}

static void event_handler(int event, void *arg)
{
    if (event == RG_EVENT_SHUTDOWN)
    {
        // DOOM fully fills the internal heap and this causes some shutdown
        // steps to fail so we try to free everything!
        Z_FreeTags(0, PU_MAX);
        rg_audio_set_mute(true);
    }
    else if (event == RG_EVENT_REDRAW)
    {
        rg_display_submit(update, 0);
    }
}

bool is_iwad(const char *path)
{
    char header[16] = {0};
    void *data = &header;
    size_t data_len = 16;
    if (rg_extension_match(path, "zip"))
        rg_storage_unzip_file(path, NULL, &data, &data_len, RG_FILE_USER_BUFFER);
    else
        rg_storage_read_file(path, &data, &data_len, RG_FILE_USER_BUFFER);
    return header[0] == 'I' && header[1] == 'W';
}

static void options_handler(rg_gui_option_t *dest)
{
    *dest++ = (rg_gui_option_t){0, _("Gamma Boost"), "-", RG_DIALOG_FLAG_NORMAL, &gamma_update_cb};
    *dest++ = (rg_gui_option_t)RG_DIALOG_END;
}

void app_main()
{
    const rg_handlers_t handlers = {
        .loadState = &load_state_handler,
        .saveState = &save_state_handler,
        .reset = &reset_handler,
        .screenshot = &screenshot_handler,
        .event = &event_handler,
        .options = &options_handler,
    };

    app = rg_system_init(AUDIO_SAMPLE_RATE, &handlers, NULL);
#ifdef RG_ALLINONE
    if (!sys_on(SYS_SOUND))
        rg_audio_set_mute(true);   // speaker switched off in Boot Manager > Settings
    RG_LOGI("speaker %s (Boot Manager > Settings), volume %d%%", sys_on(SYS_SOUND) ? "on" : "OFF",
            rg_audio_get_volume());
#endif
    rg_system_set_tick_rate(TICRATE);

    SCREENWIDTH = RG_MIN(rg_display_get_width(), MAX_SCREENWIDTH);
    SCREENHEIGHT = RG_MIN(rg_display_get_height(), MAX_SCREENHEIGHT);

    update = rg_surface_create(SCREENWIDTH, SCREENHEIGHT, RG_PIXEL_PAL565_BE, MEM_FAST);

    const char *iwad = NULL;
    const char *pwad = NULL;

    // All-in-one device: our own start screen picks the game (the Boot Manager starts DOOM directly)
    if (!doom_start_screen(I_DoomExeDir(), is_iwad, &iwad, &pwad))
        rg_system_exit();   // back to the Boot Manager
    app->romPath = pwad ? pwad : iwad;   // the start screen shows "Loading..." until DOOM draws

    myargv = doom_argv;
    myargc = pwad ? 7 : 5;
    doom_argv[0] = "doom";
    doom_argv[1] = "-save";
    doom_argv[2] = RG_BASE_PATH_SAVES "/doom";
    doom_argv[3] = "-iwad";
    doom_argv[4] = iwad;
    doom_argv[5] = "-file";
    doom_argv[6] = pwad;
    doom_argv[myargc] = 0;

#ifdef ESP_PLATFORM
    // Some things might be nice to place in internal RAM, but I do not have time to find such
    // structures. So for now, prefer external RAM for most things except the framebuffer which
    // is allocated above.
    heap_caps_malloc_extmem_enable(0);
#endif

    Z_Init();
    D_DoomMain();
}
