// Finds MP3, WAV, FLAC, M4A and MIDI files in /sd/songs and sorts them by name.
#include "library.h"
#include "board.h"
#include "mp4.h"
#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <ctype.h>
#include "esp_log.h"

static song_t *songs;
static int count;

static int ends_with(const char *s, const char *ext)
{
    size_t ls = strlen(s), le = strlen(ext);
    return ls > le && strcasecmp(s + ls - le, ext) == 0;
}

static int cmp(const void *a, const void *b)
{
    return strcasecmp(((const song_t *)a)->name, ((const song_t *)b)->name);
}

int library_scan(void)
{
    for (int i = 0; i < count; i++) { free(songs[i].name); free(songs[i].path); }
    free(songs);
    songs = NULL;
    count = 0;

    DIR *dir = opendir(SONGS_DIR);
    if (!dir)
    {
        ESP_LOGW("library", "Folder %s not found", SONGS_DIR);
        return 0;
    }
    int cap = 0;
    struct dirent *e;
    while ((e = readdir(dir)))
    {
        const char *n = e->d_name;
        if (n[0] == '.') continue;
        song_kind_t kind;
        int ext_len;
        if (ends_with(n, ".mp3")) { kind = KIND_MP3; ext_len = 4; }
        else if (ends_with(n, ".wav")) { kind = KIND_WAV; ext_len = 4; }
        else if (ends_with(n, ".mid")) { kind = KIND_MIDI; ext_len = 4; }
        else if (ends_with(n, ".midi")) { kind = KIND_MIDI; ext_len = 5; }
        else if (ends_with(n, ".flac")) { kind = KIND_FLAC; ext_len = 5; }
#ifdef HAVE_MP4
        else if (ends_with(n, ".m4a")) { kind = KIND_M4A; ext_len = 4; }
#endif
        else continue;

        if (count == cap)
        {
            cap = cap ? cap * 2 : 64;
            songs = realloc(songs, cap * sizeof(song_t));
        }
        size_t len = strlen(n);
        song_t *s = &songs[count++];
        s->kind = kind;
        s->name = strndup(n, len - ext_len);
        s->path = malloc(strlen(SONGS_DIR) + len + 2);
        sprintf(s->path, "%s/%s", SONGS_DIR, n);
        // Make "my_song-name" read a bit nicer
        for (char *p = s->name; *p; p++)
            if (*p == '_') *p = ' ';
    }
    closedir(dir);
    qsort(songs, count, sizeof(song_t), cmp);
    ESP_LOGI("library", "Found %d songs", count);
    return count;
}

int library_count(void) { return count; }

const song_t *library_get(int index)
{
    return (index >= 0 && index < count) ? &songs[index] : NULL;
}

const char *library_kind_name(song_kind_t kind)
{
    return kind == KIND_MP3 ? "MP3" : kind == KIND_WAV ? "WAV" : kind == KIND_FLAC ? "FLAC" : kind == KIND_M4A ? "M4A" : "MIDI";
}

int library_count_kind(song_kind_t kind)
{
    int n = 0;
    for (int i = 0; i < count; i++)
        n += songs[i].kind == kind;
    return n;
}
