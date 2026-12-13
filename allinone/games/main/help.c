// "How to play" cards: what the game is about and which button does what.
// They show up the first time a game is opened, in every pause menu, and with START in the menu.
// Text format: "what it's about|key=what it does|key=what it does..."
#include "games.h"
#include "theme.h"   // menus follow Dark / Light + accent (the games keep their colors)
#include "help.h"
#include <stdio.h>
#include <string.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_heap_caps.h"
#include "touch.h"

static const struct { const char *name, *text; } HELP[] = {
    // ---- games
    {"Star Flight", "Fly through the rings, dodge the rocks! Every hit costs a shield. A blue crystal gives one back.|Stick / tilt=steer|B / click=laser|Finger=steer + laser|MENU=pause"},
    {"Beat Stars", "Arrows come down on the music. Push that way when an arrow is in its ring! Many in a row = more points.|Stick=hit the arrow|Finger=tap the lane|MENU / C=pause"},
    {"Sand Lab", "A box full of grains. Fire burns wood, lava + water = stone, plants drink water, powder goes BANG!|Stick + B / click=pour|Finger=pour, or pick below|C / MODE=other stuff|MENU=new scene, empty, quit"},
    {"Loud Bird", "Your VOICE is the joystick! Be quiet first (it listens to the room), then sing, shout or clap.|Loud=fly up|Quiet=fall|MENU / C=pause"},
    {"Life", "Cells live and die by 3 rules: 2 or 3 neighbors = it stays, 3 around an empty square = a new cell, else it dies. Draw some and press Play!|Stick + click=draw (when stopped)|Finger=draw cells|MENU=play / stop|Up / down=speed (while playing)|MODE=mix in random cells|C=back"},
    {"Fractals", "Math pictures you can zoom into forever: every point is worked out with z = z x z + c.|Tap / click=zoom in there|A / C=zoom out|Stick=move|MODE=other colors|MENU=Julia or Mandelbrot"},
    {"Chill", "Calm scenes to watch: aquarium, fireworks, lava lamp, rain and stars.|Left / right=other scene|Tap / click=a little magic|C=back"},
    {"Wolfenstein 3D", "Escape the castle! The game files go on the SD card (wolf3d folder).|A=fire|B=open doors|C=next weapon|Hold click=run|Hold MODE=sidestep|MENU=menu"},
    {"Retro Games", "Old console games from the SD card (roms/nes, roms/gb...). It opens the picker in the Boot Manager.|A=A|B or C=B|Click=START|MODE=SELECT|MENU=save, load, quit"},
    {"DOOM", "The famous 3D shooter. The WAD files are on the SD card (roms/doom).|A=fire|B=use, open doors|C=next weapon|Hold click=run|MENU=menu|MODE=map"},
    {"Fizz Tap", "Pour drinks for funny customers. Stop exactly on the line for a PERFECT! The foam rises, then sinks: wait and top it up.|Stick in circles=pour (like a crank)|Hold B=pour slowly|Click / A / C=serve (or tap the bell)|Hold MODE / tilt=tilt the glass: less foam|MENU=pause"},
    {"Spin It!", "Ask a question and spin the wheel: it picks an answer, just by luck. Make your own wheels too, like \"What will I eat?\" with your favorite foods.|Click / B / tap / shake=spin|Up=type a new question|Left / right=other wheels|MODE=change the answers|C=back"},
    {"Runner", "Run as far as you can! Jump over boxes, duck under birds, grab the coins. Your Pixel Art hero can run too!|Click / B / up=jump (in the air: jump again)|Down=duck (in the air: drop fast)|MENU=pause"},
    {"Tilt Racer", "Race down the road, pass the cars and reach every checkpoint before the time runs out.|Tilt / stick=steer|B / click=NITRO boost|C / A=brake|MENU=pause"},
    {"Air Hockey", "Hit the puck into the other goal. First to 7! Play the CPU, or a friend who plays with touch.|Stick=move your mallet (left)|Player 2=drag on the right half|MENU=pause"},
    {"Quick Draw", "Wait... wait... at DRAW! press your button first. Too early = you lose the round!|Player 1 (left)=A button|Player 2 (right)=B button|1 player=it measures how fast you are"},
    {"Pet", "Your own little pet! It gets hungry, bored, tired and dirty, also while the device is off. Take good care and it grows up.|Left / right=choose|Click / B=do it|Tap the pet=pat it|C=back"},
    {"Blocks", "Stack the falling blocks. A full row disappears. Don't let them reach the top!|Left / right=move|Up / click=turn|Down=faster|A / C=drop|MENU=pause"},
    {"Snake", "Eat the food to grow longer. Don't bite yourself!|Stick=steer|MENU=pause"},
    {"Mines", "Open every square that has no mine. A number tells how many mines touch that square.|Stick=move|Click / B=open|A / C=flag|MENU=pause"},
    {"Maze", "Find the yellow exit. Every level the maze gets bigger.|Stick=walk|MENU=pause"},
    {"Chess", "Checkmate the other king! Play the CPU or a friend.|Stick=move|Click=pick a piece, click again to move|C=undo|MENU=menu|Touch=tap the squares"},
    {"Reversi", "Trap discs between two of yours: they flip to your color. Most discs at the end wins.|Stick=move|Click=put a disc|C=undo|MENU=menu"},
    {"Whack-a-Mole", "Bonk the moles! A gold mole = 3 points. Don't hit the bombs!|Stick=move the hammer|Click / B=whack|Touch=tap a hole"},
    {"Sudoku", "Every row, column and box gets 1 to 9 exactly once.|Stick=move|Click=number pad|C=clear|MENU=menu"},
    {"Tic Tac Toe", "Three in a row wins!|Stick=move|Click=put your X"},
    {"Bricks", "Bounce the ball and break every brick.|Stick or tilt=move the bat|Click=launch the ball|MENU=pause"},
    {"Flashcards", "Learn with cards from the SD card (/flashcards).|Click=flip the card|Left / right=back / next|Up=I knew it|Down=not yet (comes back)|MENU=menu"},
    {"Star Shooter", "Stop the alien waves! Your ship shoots by itself. Blue star = double shot, heart = extra life.|Stick or tilt=fly (also up / down)|MENU=pause"},
    {"Tiles", "Slide the tiles: two the same merge (2+2=4). Can you make 2048?|Stick=slide|A / C=undo|MENU=pause"},
    {"Memory", "Watch the lights, then do the same pattern. It gets one longer every round.|Stick=push towards a light"},
    {"Four in a Row", "Four of your color in a line wins: across, down or slanted.|Left / right=column|Click=drop"},
    {"Marble Maze", "Tilt the device to roll the marble to the green goal. Watch out for the holes!|Tilt=roll (or the stick)|MENU=pause"},
    {"Sorcery Clash", "A 3D arena: train your star moves on the dummy.|Stick=walk and turn|B=punch|Click=dash|Hold C + stick=moves 1 to 4|A=special|MODE=ultimate (bar full)"},
    {"Block World", "Dig, collect, build and craft in a world of blocks.|Stick=walk, up=jump|B (hold)=dig|A=place|MODE=next block|Hold C + stick=cursor|MENU=craft, save"},
    {"Gem Match", "Swap two gems to make lines of 3. Four = striped gem, five = rainbow gem!|Click=pick a gem|Stick=swap that way|Touch=tap two gems"},
    {"Ragdoll Lab", "A physics box: drop things, grab them, throw them, blow them up!|Stick=move the hand|B / click (hold)=use|Shake / tilt=throw everything around"},
    // ---- studio
    {"Room Monitor", "How warm, damp and loud is your room? It draws a graph while it's open (a point every 5 seconds).|Left / right=other graph|MODE=save to /room/room.csv every minute|C=back"},
    {"Space Synth", "Slide and it sings! Left - right is how high, up - down how bright. It always sounds good, because it follows a scale.|Finger=play|Stick + hold B=play|MENU=other sound|MODE=other scale|C=back"},
    {"Time-lapse", "Film: one picture every few seconds, then hours become a short film in /videos. Guard: a photo of everything that moves, in /pictures/guard.|Click=start / stop|Left / right=how often|MODE=film / guard|C=back"},
    {"Voice Recorder", "Record with the microphone of the board. The files are WAV, in /recordings on the SD card.|Click=record / stop, or play|Up / down=choose a recording|MODE=funny voice (robot, giant, echo...)|C=back"},
    {"Sound Show", "Put on some music (or sing!) and watch it turn into light. The microphone listens.|Left / right=other look|Tap=other look|C=back"},
    {"Tuner", "Play one string close to the board. The needle in the green middle = in tune.|Left / right=instrument|C=back"},
    {"Math Music", "Songs made from ONE line of math. t counts up 8000 times a second; the formula turns t into sound. Add your own in the SD card file /mathmusic/my songs.txt (name = formula).|Left / right + click=the buttons|Up=edit the formula|Down=mix: a new song|MODE=wave or picture|MENU=speed, start again...|x, y in a formula=the joystick plays it|C=back"},
    {"To-Do", "Write what you have to do, tick it off when it's done.|Up / down=choose|Click=done / not done|MENU=add|MODE=delete|C=back"},
    {"Converter", "Type a number: see it in every other unit (cm, inch, kg, pound, C, F...).|Stick + click=the keys|MODE=other unit|MENU=other kind|Tap a result=use that one|C=back"},
    {"Flashlight", "The screen becomes a lamp: white, warm, red for the night, rainbow, disco, strobe and SOS.|Left / right / tap=other light|Up / down=brighter / softer|C=back"},
    {"Metronome", "Tick-tock to play music in time. The first beat is higher.|Up / down=faster / slower|Left / right=beats in a bar|Click=start / stop|MODE=tap the tempo|C=back"},
    {"Morse Code", "Letters made of short and long beeps. Send a message, key one in yourself or look at the table.|Up / down + click=choose|Click / B / finger=key (short = dot, long = dash)|C=back"},
    {"Camera", "Photos, video, slow-mo and time-lapse with the camera board.|Left / right=mode|Click=photo / record|MENU=settings|C=back"},
    {"Photo Booth", "4 photos with a countdown and a cool filter. They are saved as a photo strip in /pictures/booth.|Left / right=filter|Click=start (3, 2, 1...)|C=back"},
    {"AI Vision", "A tiny AI looks through the camera: faces (and moods) or hands (and gestures).|Left / right=faces or hands|Click=learn my normal face|C=back"},
    {"Paint", "Draw and save real pictures (PNG) on the SD card.|Stick=move|Hold click / B=draw|MENU=tools and colors|C=undo|MODE=eraser|Touch=draw with a finger"},
    {"Pixel Art", "Draw small pixel pictures (16 x 16). Save one as the hero of Runner!|Stick=move|Click / B=paint|C=pick the color under the cursor|MENU=menu (tools, save, hero, PNG)|Hold C=back (it saves)|Touch=draw"},
    {"Data Music", "Every file is just numbers: here you HEAR them and SEE them as colors. Try a picture, a song file, the flash or the RAM!|B / click=play / pause|Left / right=jump|Up / down=faster / slower|MODE=sound: raw, smooth, notes, chords|MENU=listen to something else|C=back"},
    {"Code Lab", "Program the robot with blocks! Reach the star. Or draw with the turtle, or type real Python (last in the list).|Up / down=place in the program|Left / right=choose a block|Click=add it|C=delete|MODE=change the number|MENU=run"},
    {"Notepad", "Type texts, saved on the SD card in /texts.|Stick=choose a key|Click=type it|C=delete|MODE=shift|MENU=menu"},
    {"Beat Lab", "Make beats! Every row is a sound, every square a step in time.|Stick=choose a square|Click=on / off|MENU=play / stop|MODE=other note|C=menu (save, patterns, speed)|Touch=tap the squares"},
    {"Band Machine", "Drums, bass, guitar, piano... make a whole band play.|Stick=choose a square|Click=on / off|MENU=play / stop|MODE=other note|C=menu|Touch=tap the squares"},
    {"Voice Box", "Beatbox and choir: every sound is a voice.|Stick=choose a square|Click=on / off|MENU=play / stop|MODE=other note|C=menu"},
    {"Chip Tune", "8-bit music like old game consoles.|Stick=choose a square|Click=on / off|MENU=play / stop|MODE=other note|C=menu"},
    {"Melody Maker", "Put notes on the grid: up = higher, right = later. 4 instruments and drums.|Stick=move|Click=add / remove a note|MODE=note length|MENU=play / stop|C=menu"},
    {"Piano", "Play 16 instruments, or learn a song (the next key lights up).|Left / right=key|Hold click=play|Up / down=octave|MODE=instrument|MENU=learn a song|Touch=the keys"},
    {"Calculator", "Plus, minus, times, divided by.|Stick + click=press a button|Touch=tap the buttons"},
    {"Dice & Coin", "Roll dice, flip a coin, pick a number or spin the wheel.|Left / right=which one|Click=roll|Up / down=how many|Shake=roll too"},
    {"Text Reader", "Read the .txt files in /texts.|Up / down=scroll|Left / right=page|MENU=text size|C=back"},
};

const char *help_text(const char *name)
{
    for (unsigned i = 0; i < sizeof(HELP) / sizeof(HELP[0]); i++)
        if (!strcasecmp(HELP[i].name, name)) return HELP[i].text;
    return NULL;
}

// draw text inside a width, breaking between words. Returns the y below it.
static int wrap(int x, int y, int w, const char *t, int len, const font_t *f, uint16_t col, int line_h)
{
    char line[96];
    int n = 0, last_space = -1;
    const char *start = t;
    for (int i = 0; i <= len; i++)
    {
        char c = i < len ? t[i] : 0;
        if (c == ' ' || c == 0)
        {
            int l = (int)(t + i - start);
            if (l > 94) l = 94;
            memcpy(line, start, l);
            line[l] = 0;
            if (gfx_text_width(line, f) > w && last_space >= 0)
            {
                int k = (int)(t + last_space - start);
                memcpy(line, start, k);
                line[k] = 0;
                gfx_text(x, y, line, f, col, 0);
                y += line_h;
                n++;
                start = t + last_space + 1;
                i = last_space;
                last_space = -1;
                continue;
            }
            last_space = i;
        }
    }
    if (*start && start < t + len)
    {
        int l = (int)(t + len - start);
        if (l > 94) l = 94;
        memcpy(line, start, l);
        line[l] = 0;
        gfx_text(x, y, line, f, col, 0);
        y += line_h;
    }
    return y;
}

void help_show(const char *name, uint16_t color)
{
    const char *t = help_text(name);
    if (!t) return;
    static uint16_t *backup;
    if (!backup) backup = heap_caps_malloc(SCREEN_W * SCREEN_H * 2, MALLOC_CAP_SPIRAM);
    if (backup) memcpy(backup, lcd_framebuffer(), SCREEN_W * SCREEN_H * 2);
    // darken what's behind
    uint16_t *fb = lcd_framebuffer();
    for (int i = 0; i < SCREEN_W * SCREEN_H; i++)
    {
        uint16_t v = (uint16_t)(fb[i] >> 8 | fb[i] << 8);
        v = (v >> 1) & 0x7BEF;
        v = (v >> 1) & 0x7BEF;
        fb[i] = (uint16_t)(v >> 8 | v << 8);
    }
    int x = 16, y = 14, w = SCREEN_W - 32, h = SCREEN_H - 28;
    gfx_popup(x, y, w, h, color);
    // title with a "?" badge
    gfx_circle(x + 21, y + 20, 11, color);
    gfx_text_center(x + 22, y + 12, "?", F_BOLD, HEX(TH_BG));
    char title[48];
    snprintf(title, sizeof(title), "How to play: %s", name);
    gfx_text(x + 39, y + 12, title, F_BOLD, th.bright, w - 49);
    const char *bar = strchr(t, '|');
    int len = bar ? (int)(bar - t) : (int)strlen(t);
    int ty = wrap(x + 12, y + 38, w - 24, t, len, F_SMALL, th.muted, 14) + 6;
    // the buttons: key on the left (in a pill), what it does on the right
    while (bar && ty < y + h - 30)
    {
        const char *s = bar + 1;
        bar = strchr(s, '|');
        int l = bar ? (int)(bar - s) : (int)strlen(s);
        char item[96];
        if (l > 95) l = 95;
        memcpy(item, s, l);
        item[l] = 0;
        char *eq = strchr(item, '=');
        if (!eq) continue;
        *eq = 0;
        int kw = gfx_text_width(item, F_BOLD_S) + 12;
        if (kw > 140) kw = 140;
        gfx_round_rect(x + 12, ty, kw, 16, 8, th.card2);
        gfx_text(x + 18, ty + 2, item, F_BOLD_S, color, kw - 10);
        gfx_text(x + 20 + kw, ty + 1, eq + 1, F_SMALL, th.bright, w - kw - 34);
        ty += 19;
    }
    gfx_button(SCREEN_W / 2 - 60, y + h - 25, 120, 19, "Got it!", true, th.accent);
    lcd_flush();
    vTaskDelay(pdMS_TO_TICKS(250));
    for (int i = 0; i < 20; i++) { input_poll(); vTaskDelay(pdMS_TO_TICKS(5)); }   // forget the press that opened it
    while (1)
    {
        input_event_t ev = game_input();
        int tx, ty2;
        if (ev == EV_SELECT || ev == EV_STOP || ev == EV_SELECT_LONG || touch_tap(&tx, &ty2)) break;
        vTaskDelay(pdMS_TO_TICKS(15));
    }
    SFX_SELECT();
    if (backup) memcpy(lcd_framebuffer(), backup, SCREEN_W * SCREEN_H * 2);
}

// the first time a game opens: show its card once
void help_first_time(const char *name, uint16_t color)
{
    if (!help_text(name)) return;
    uint32_t h = 5381;
    for (const char *s = name; *s; s++) h = h * 33 + (unsigned char)*s;
    char key[12];
    snprintf(key, sizeof(key), "h%08lx", (unsigned long)(h & 0x0FFFFFFF));
    if (score_load(key, 0)) return;
    score_save(key, 1);
    gfx_clear(th.bg);
    help_show(name, color);
}
