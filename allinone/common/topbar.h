// The top bar of every program: a little pill at the top of the screen with the clock, a running timer or
// stopwatch and the music that plays in the background. It survives app switches (saved in NVS "bar", timed with the
// RTC clock that keeps counting through restarts). When a timer ends in ANY app, a banner drops down and beeps.
// Settings > Look > Top bar: 0 = only when something runs, 1 = always (with the clock), 2 = off.
#pragma once
#include <stdbool.h>
#include <stdint.h>

void topbar_init(void);                          // call once at the start of a program (after nvs_flash_init)
// drawing (lcd_flush calls these around sending the picture; the pixels under the bar are put back afterwards)
bool topbar_overlay_begin(void);
void topbar_overlay_end(void);
// input: returns 0 (= EV_NONE) when the press only closed the "time's up" banner
int topbar_filter(int ev);
bool topbar_alarm_on(void);                      // the "time's up" banner shows now

// the timer / stopwatch (the Timer app uses these)
void topbar_set_timer(int64_t left_ms, int64_t total_ms, const char *name);   // a countdown (left_ms < 0 = none)
void topbar_set_stopwatch(int64_t ms);                   // counting up from ms (< 0 = none)
int64_t topbar_timer_left_ms(void);                      // -1 = no countdown
int64_t topbar_timer_total_ms(void);
const char *topbar_timer_name(void);
int64_t topbar_stopwatch_ms(void);                       // -1 = no stopwatch
void topbar_hide_clock(bool hide);
void topbar_suppress(bool hide);                         // no pill in this screen (it shows the timer itself); the banner still works                       // the program shows the clock itself (Boot Manager)
void topbar_own_alarm(bool yes);                         // true: this app shows its own "time's up" (no banner)

void topbar_music(const char *title);                    // NULL = no background music
uint64_t topbar_now_us(void);                            // the clock that survives restarts

// every program can make a beep for the banner (weak: silent if a program has no speaker code)
void topbar_beep(void);

// ---- the phone buttons at the bottom: back, home and recent apps (Settings > Phone buttons: off / always / pop up)
// Only programs with a touch screen show them (they call topbar_nav_setup). Their touch.c asks topbar_nav_zone and
// topbar_nav_tap; a "back" comes out of input_poll as the program's own back event (through topbar_filter).
enum { NAV_NONE = 0, NAV_BACK, NAV_HOME, NAV_RECENT };
void topbar_nav_setup(int back_event, bool can_redraw);   // can_redraw: may send the bar to the screen right after a tap
bool topbar_nav_zone(int x, int y);                       // this screen point belongs to the phone buttons now
bool topbar_nav_tap(int x, int y);                        // a tap: true = it was for the phone buttons
int topbar_nav_height(void);                              // how much of the bottom the bar covers now (0 = none)
void topbar_go_home(void);                                // weak: every program can do its own (a nicer goodbye)
void topbar_go_recents(void);                             // the Boot Manager opens "recent apps"
bool topbar_nav_local(int button);                        // weak: true = this program handles home / recent itself
