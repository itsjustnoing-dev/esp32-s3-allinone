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
    {"Star Flight", "Fly through the rings, dodge the rocks! Every hit costs a shield. A blue crystal gives one back.|Stick / tilt=steer|A / click=laser|Finger=steer + laser|#=pause"},
    {"Beat Stars", "Arrows come down on the music. Push that way when an arrow is in its ring! Many in a row = more points.|Stick=hit the arrow|Finger=tap the lane|# / B=pause"},
    {"Sand Lab", "A box full of grains. Fire burns wood, lava + water = stone, plants drink water, powder goes BANG!|Stick + A / click=pour|Finger=pour, or pick below|B / D=other stuff|#=new scene, empty, quit"},
    {"Loud Bird", "Your VOICE is the joystick! Be quiet first (it listens to the room), then sing, shout or clap.|Loud=fly up|Quiet=fall|# / B=pause"},
    {"Life", "Cells live and die by 3 rules: 2 or 3 neighbors = it stays, 3 around an empty square = a new cell, else it dies. Draw some and press Play!|Stick + click=draw (when stopped)|Finger=draw cells|#=play / stop|Up / down=speed (while playing)|D=mix in random cells|B=back"},
    {"Fractals", "Math pictures you can zoom into forever: every point is worked out with z = z x z + c.|Tap / click=zoom in there|C / B=zoom out|Stick=move|D=other colors|#=Julia or Mandelbrot"},
    {"Chill", "Calm scenes to watch: aquarium, fireworks, lava lamp, rain and stars.|Left / right=other scene|Tap / click=a little magic|B=back"},
    {"Wolfenstein 3D", "Escape the castle! The game files go on the SD card (wolf3d folder).|C=fire|A=open doors|B=next weapon|Hold click=run|Hold D=sidestep|#=menu"},
    {"Retro Games", "Old console games from the SD card (roms/nes, roms/gb...). It opens the picker in the Boot Manager.|C=A|B or B=A|Click=START|D=SELECT|#=save, load, quit"},
    {"DOOM", "The famous 3D shooter. The WAD files are on the SD card (roms/doom).|C=fire|A=use, open doors|B=next weapon|Hold click=run|#=menu|D=map"},
    {"Fizz Tap", "Pour drinks for funny customers. Stop exactly on the line for a PERFECT! The foam rises, then sinks: wait and top it up.|Stick in circles=pour (like a crank)|Hold A=pour slowly|Click / C / B=serve (or tap the bell)|Hold D / tilt=tilt the glass: less foam|#=pause"},
    {"Spin It!", "Ask a question and spin the wheel: it picks an answer, just by luck. Make your own wheels too, like \"What will I eat?\" with your favorite foods.|Click / A / tap / shake=spin|Up=type a new question|Left / right=other wheels|D=change the answers|B=back"},
    {"Runner", "Run as far as you can! Jump over boxes, duck under birds, grab the coins. Your Pixel Art hero can run too!|Click / A / up=jump (in the air: jump again)|Down=duck (in the air: drop fast)|#=pause"},
    {"Tilt Racer", "Race down the road, pass the cars and reach every checkpoint before the time runs out.|Tilt / stick=steer|A / click=NITRO boost|B / C=brake|#=pause"},
    {"Air Hockey", "Hit the puck into the other goal. First to 7! Play the CPU, or a friend who plays with touch.|Stick=move your mallet (left)|Player 2=drag on the right half|#=pause"},
    {"Quick Draw", "Wait... wait... at DRAW! press your button first. Too early = you lose the round!|Player 1 (left)=C key or click|Player 2 (right)=A or B key|1 player=it measures how fast you are"},
    {"Pet", "Your own little pet! It gets hungry, bored, tired and dirty, also while the device is off. Take good care and it grows up.|Left / right=choose|Click / A=do it|Tap the pet=pat it|B=back"},
    {"Blocks", "Stack the falling blocks. A full row disappears. Don't let them reach the top!|Left / right=move|Up / click=turn|Down=faster|C / B=drop|#=pause"},
    {"Snake", "Eat the food to grow longer. Don't bite yourself!|Stick=steer|#=pause"},
    {"Mines", "Open every square that has no mine. A number tells how many mines touch that square.|Stick=move|Click / A=open|C / B=flag|#=pause"},
    {"Maze", "Find the yellow exit. Every level the maze gets bigger.|Stick=walk|#=pause"},
    {"Chess", "Checkmate the other king! Play the CPU or a friend.|Stick=move|Click=pick a piece, click again to move|B=undo|#=menu|Touch=tap the squares"},
    {"Reversi", "Trap discs between two of yours: they flip to your color. Most discs at the end wins.|Stick=move|Click=put a disc|B=undo|#=menu"},
    {"Whack-a-Mole", "Bonk the moles! A gold mole = 3 points. Don't hit the bombs!|Stick=move the hammer|Click / A=whack|Touch=tap a hole"},
    {"Sudoku", "Every row, column and box gets 1 to 9 exactly once.|Stick=move|Click=number pad|B=clear|#=menu"},
    {"Tic Tac Toe", "Three in a row wins!|Stick=move|Click=put your X"},
    {"Bricks", "Bounce the ball and break every brick.|Stick or tilt=move the bat|Click=launch the ball|#=pause"},
    {"Flashcards", "Learn with cards from the SD card (/flashcards).|Click=flip the card|Left / right=back / next|Up=I knew it|Down=not yet (comes back)|#=menu"},
    {"Star Shooter", "Stop the alien waves! Your ship shoots by itself. Blue star = double shot, heart = extra life.|Stick or tilt=fly (also up / down)|#=pause"},
    {"Tiles", "Slide the tiles: two the same merge (2+2=4). Can you make 2048?|Stick=slide|C / B=undo|#=pause"},
    {"Quick Math", "Type the answer of every sum before the minute is over. Fast and right: 3 in a row gives extra points. Wrong costs 2 seconds.|0-9=the answer|C=delete|B / #=pause|Touch=the keys on the screen"},
    {"Code Breaker", "Find the secret number. Green dot = a digit is right and in the right place. Yellow ring = it is in the code, but in another place.|0-9=digits|A=try it|C=delete|#=pause"},
    {"Lights Out", "Every key flips its own light and the ones above, below, left and right. Get them all off!|16 keys=the 16 lights|Stick + click=also works|Hold click=menu"},
    {"Drum Pad", "The 16 keys are 16 sounds. Record a loop and play on top of it.|16 keys=play|Stick to the right=the buttons (sounds, record, loop, back)|Touch=tap the pads"},
    {"Memory", "Watch the lights, then do the same pattern. It gets one longer every round.|Stick=push towards a light"},
    {"Four in a Row", "Four of your color in a line wins: across, down or slanted.|Left / right=column|Click=drop"},
    {"Marble Maze", "Tilt the device to roll the marble to the green goal. Watch out for the holes!|Tilt=roll (or the stick)|#=pause"},
    {"Sorcery Clash", "A 3D arena: train your star moves on the dummy.|Stick=walk and turn|A=punch|Click=dash|Hold B + stick=moves 1 to 4|C=special|D=ultimate (bar full)"},
    {"Block World", "Dig, collect, build and craft in a world of blocks.|Stick=walk, up=jump|A (hold)=dig|C=place|D=next block|Hold B + stick=cursor|#=craft, save"},
    {"Gem Match", "Swap two gems to make lines of 3. Four = striped gem, five = rainbow gem!|Click=pick a gem|Stick=swap that way|Touch=tap two gems"},
    {"Ragdoll Lab", "A physics box: drop things, grab them, throw them, blow them up!|Stick=move the hand|A / click (hold)=use|Shake / tilt=throw everything around"},
    // ---- studio
    {"Room Monitor", "How warm, damp and loud is your room? It draws a graph while it's open (a point every 5 seconds).|Left / right=other graph|D=save to /room/room.csv every minute|B=back"},
    {"Space Synth", "Slide and it sings! Left - right is how high, up - down how bright. It always sounds good, because it follows a scale.|Finger=play|Stick + hold A=play|#=other sound|D=other scale|B=back"},
    {"Time-lapse", "Film: one picture every few seconds, then hours become a short film in /videos. Guard: a photo of everything that moves, in /pictures/guard.|Click=start / stop|Left / right=how often|D=film / guard|B=back"},
    {"Voice Recorder", "Record with the microphone of the board. The files are WAV, in /recordings on the SD card.|Click=record / stop, or play|Up / down=choose a recording|1=amplifier (Auto makes quiet voices loud)|D=funny voice (robot, giant, echo...)|B=back"},
    {"Sound Show", "Put on some music (or sing!) and watch it turn into light. The microphone listens.|Left / right=other look|Tap=other look|B=back"},
    {"Tuner", "Play one string close to the board. The needle in the green middle = in tune.|Left / right=instrument|B=back"},
    {"Math Music", "Songs made from ONE line of math. t counts up 8000 times a second; the formula turns t into sound. Add your own in the SD card file /mathmusic/my songs.txt (name = formula).|Left / right + click=the buttons|Up=edit the formula|Down=mix: a new song|D=wave or picture|#=speed, start again...|x, y in a formula=the joystick plays it|B=back"},
    {"To-Do", "Write what you have to do, tick it off when it's done.|Up / down=choose|Click=done / not done|#=add|D=delete|B=back"},
    {"Converter", "Type a number: see it in every other unit (cm, inch, kg, pound, C, F...).|Stick + click=the keys|D=other unit|#=other kind|Tap a result=use that one|B=back"},
    {"Flashlight", "The screen becomes a lamp (white, warm, red for the night, disco, strobe, SOS), or use the white light of the camera board.|D=screen, camera light or both|Left / right / tap=other light|Up / down=brighter / softer|Click=on / off (camera light)|B=back"},
    {"Metronome", "Tick-tock to play music in time. The first beat is higher.|Up / down=faster / slower|Left / right=beats in a bar|Click=start / stop|D=tap the tempo|B=back"},
    {"Morse Code", "Letters made of short and long beeps. Send a message, key one in yourself or look at the table.|Up / down + click=choose|Click / A / finger=key (short = dot, long = dash)|B=back"},
    {"Camera", "Photos, video, slow-mo and time-lapse with the camera board.|Left / right=mode|Click=photo / record|1=flash: off, for photos, always on|3=microphone on / off (videos)|#=settings|B=back"},
    {"Photo Booth", "4 photos with a countdown and a cool filter. They are saved as a photo strip in /pictures/booth.|Left / right=filter|Click=start (3, 2, 1...)|B=back"},
    {"AI Vision", "The AI looks through the camera and says what it sees: people, things, tools, fingers, emotions. Start the AI Brain on your computer! FACE and HANDS work without it.|Left / right=all, faces or hands|Click / 1=voice on / off|B=back"},
    {"Paint", "Draw and save real pictures (PNG) on the SD card.|Stick=move|Hold click / A=draw|#=tools and colors|B=undo|D=eraser|Touch=draw with a finger"},
    {"Pixel Art", "Draw small pixel pictures (16 x 16). Save one as the hero of Runner!|Stick=move|Click / A=paint|B=pick the color under the cursor|#=menu (tools, save, hero, PNG)|Hold B=back (it saves)|Touch=draw"},
    {"Data Music", "Every file is just numbers: here you HEAR them and SEE them as colors. Try a picture, a song file, the flash or the RAM!|A / click=play / pause|Left / right=jump|Up / down=faster / slower|D=sound: raw, smooth, notes, chords|#=listen to something else|B=back"},
    {"Code Lab", "Program the robot with blocks! Reach the star. Or draw with the turtle, or type real Python (last in the list).|Up / down=place in the program|Left / right=choose a block|Click=add it|B=delete|D=change the number|#=run"},
    {"Notepad", "Type texts, saved on the SD card in /texts.|Stick=choose a key|Click=type it|B=delete|D=shift|#=menu"},
    {"Beat Lab", "Make beats! Every row is a sound, every square a step in time.|Stick=choose a square|Click=on / off|#=play / stop|D=other note|B=menu (save, patterns, speed)|Touch=tap the squares"},
    {"Band Machine", "Drums, bass, guitar, piano... make a whole band play.|Stick=choose a square|Click=on / off|#=play / stop|D=other note|B=menu|Touch=tap the squares"},
    {"Voice Box", "Beatbox and choir: every sound is a voice.|Stick=choose a square|Click=on / off|#=play / stop|D=other note|B=menu"},
    {"Chip Tune", "8-bit music like old game consoles.|Stick=choose a square|Click=on / off|#=play / stop|D=other note|B=menu"},
    {"Melody Maker", "Put notes on the grid: up = higher, right = later. 4 instruments and drums.|Stick=move|Click=add / remove a note|D=note length|#=play / stop|B=menu"},
    {"Piano", "Play 16 instruments, or learn a song (the next key lights up).|Left / right=key|Hold click=play|Up / down=octave|D=instrument|#=learn a song|Touch=the keys"},
    {"Calculator", "Plus, minus, times, divided by.|Stick + click=press a button|Touch=tap the buttons"},
    {"Dice & Coin", "Roll dice, flip a coin, pick a number or spin the wheel.|Left / right=which one|Click=roll|Up / down=how many|Shake=roll too"},
    {"Text Reader", "Read the .txt files in /texts.|Up / down=scroll|Left / right=page|#=text size|B=back"},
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
