// Jokes: kid-friendly jokes, riddles and fun facts. Click shows the answer, right = next one,
// up / down = another kind (Jokes, Riddles, Fun facts), B = back. Tap the screen works too.
#include "jokes.h"
#include "syscfg.h"
#if CONFIG_IDF_TARGET_ESP32P4
#define BOARD_MIL "400"
#else
#define BOARD_MIL "240"
#endif
#include "board.h"
#include "gfx.h"
#include "input.h"
#include "touch.h"
#include <stdio.h>
#include <string.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_random.h"
#include "esp_timer.h"

#include "theme.h"
#define C_BG     th.bg       // Dark / Light: see theme.h
#define C_CARD   th.card
#define C_CARD2  th.card2
#define C_TEXT   th.text
#define C_BRIGHT th.bright
#define C_DIM    th.dim
#define F_SMALL  (&font_DejaVu12)
#define F_TEXT   (&font_DejaVu15)
#define F_BOLD   (&font_VeraBold14)
#define F_BOLDS  (&font_VeraBold11)

typedef struct { const char *q, *a; } joke_t;

static const joke_t JOKES[] = {
    {"Why did the scarecrow win an award?", "Because he was outstanding in his field!"},
    {"Why don't skeletons fight each other?", "They don't have the guts."},
    {"What do you call a fake noodle?", "An impasta!"},
    {"Why did the math book look sad?", "It had too many problems."},
    {"What do you call a bear with no teeth?", "A gummy bear!"},
    {"Why can't you give Elsa a balloon?", "Because she will let it go!"},
    {"What did the ocean say to the beach?", "Nothing, it just waved."},
    {"Why did the cookie go to the doctor?", "Because it felt crummy."},
    {"What do you call a sleeping dinosaur?", "A dino-snore!"},
    {"Why was the computer cold?", "It left its Windows open!"},
    {"What has ears but cannot hear?", "A cornfield!"},
    {"Why did the bicycle fall over?", "It was two-tired."},
    {"What do you call a cow with no legs?", "Ground beef!"},
    {"Why do bees have sticky hair?", "Because they use honeycombs!"},
    {"What did one wall say to the other wall?", "I'll meet you at the corner."},
    {"Why are ghosts bad at lying?", "Because you can see right through them!"},
    {"What do you call a pig that knows karate?", "A pork chop!"},
    {"Why did the golfer bring two pairs of pants?", "In case he got a hole in one."},
    {"How does a penguin build its house?", "Igloos it together!"},
    {"What do you call a dog magician?", "A labracadabrador!"},
    {"Why did the tomato turn red?", "Because it saw the salad dressing!"},
    {"What is a robot's favorite snack?", "Computer chips!"},
    {"Why did the student eat his homework?", "The teacher said it was a piece of cake."},
    {"What do you call a fish without eyes?", "A fsh!"},
    {"Why can't a nose be 12 inches long?", "Because then it would be a foot!"},
    {"What did the zero say to the eight?", "Nice belt!"},
    {"How do you make a tissue dance?", "Put a little boogie in it!"},
    {"Why don't eggs tell jokes?", "They'd crack each other up."},
    {"What do you call a lazy kangaroo?", "A pouch potato!"},
    {"Why did the banana go to the doctor?", "It wasn't peeling well."},
    {"What kind of tree fits in your hand?", "A palm tree!"},
    {"Why was the broom late?", "It over-swept!"},
    {"What do elves learn in school?", "The elf-abet!"},
    {"Why did the music teacher need a ladder?", "To reach the high notes."},
    {"What do you call a snowman in summer?", "A puddle."},
    {"Why do cows wear bells?", "Because their horns don't work!"},
    {"What did the left eye say to the right eye?", "Between you and me, something smells."},
    {"Why did the chicken join a band?", "Because it had the drumsticks!"},
    {"What's a computer's favorite beat?", "An algo-rhythm!"},
    {"Why are frogs so happy?", "They eat whatever bugs them."},
    {"What do you call a train carrying bubble gum?", "A chew-chew train!"},
    {"Why did the gamer bring a ladder?", "To get to the next level!"},
    {"Why did the ESP32 go to school?", "To get a little more memory!"},
    {"What do you call a pirate that skips class?", "Captain Hooky!"},
    {"Why did the moon skip dinner?", "It was already full."},
    {"What's orange and sounds like a parrot?", "A carrot!"},
    {"Why was six afraid of seven?", "Because seven eight nine!"},
    {"How do you catch a squirrel?", "Climb a tree and act like a nut!"},
    {"What do you call a dinosaur that crashes his car?", "Tyrannosaurus wrecks!"},
    {"Why did the phone wear glasses?", "It lost its contacts."},
    {"What do clouds wear under their clothes?", "Thunderwear!"},
    {"Why can't Monday lift Saturday?", "It's a weak day."},
    {"What did the drummer call his twin daughters?", "Anna One, Anna Two!"},
    {"Why did the robot go on vacation?", "To recharge its batteries."},
    {"What do you call a belt made of watches?", "A waist of time!"},
    {"Why do seagulls fly over the sea?", "If they flew over the bay, they'd be bagels!"},
    {"What did the grape do when it got stepped on?", "It let out a little wine... er, whine!"},
    {"Why do programmers like dark mode?", "Because light attracts bugs!"},
    {"What did the speaker say to the amplifier?", "You make me sound great!"},
    {"Why did the pixel go to therapy?", "It was feeling a bit low resolution."},
};
static const joke_t RIDDLES[] = {
    {"What has keys but can't open locks?", "A piano (or a keyboard)!"},
    {"What gets wetter the more it dries?", "A towel."},
    {"What has hands but can't clap?", "A clock."},
    {"What can you catch but not throw?", "A cold!"},
    {"What has a neck but no head?", "A bottle."},
    {"What goes up but never comes down?", "Your age!"},
    {"What has one eye but can't see?", "A needle."},
    {"The more you take, the more you leave behind. What are they?", "Footsteps!"},
    {"What is full of holes but still holds water?", "A sponge."},
    {"What runs but never walks?", "Water (or a river)."},
    {"What has many teeth but can't bite?", "A comb."},
    {"I'm tall when I'm young and short when I'm old. What am I?", "A candle."},
    {"What month has 28 days?", "All of them!"},
    {"What can travel around the world while staying in a corner?", "A stamp."},
    {"What has a head and a tail but no body?", "A coin."},
    {"What building has the most stories?", "The library!"},
    {"What can you break, even if you never touch it?", "A promise."},
    {"What has legs but doesn't walk?", "A table."},
    {"What begins with T, ends with T and has T in it?", "A teapot!"},
    {"Forward I'm heavy, backward I'm not. What am I?", "A ton."},
    {"What has words but never speaks?", "A book."},
    {"What comes once in a minute, twice in a moment, never in a thousand years?", "The letter M!"},
    {"If you drop me I crack, but smile at me and I smile back. What am I?", "A mirror."},
    {"What has 13 hearts but no other organs?", "A deck of cards."},
    {"What can fill a room but takes up no space?", "Light!"},
};
static const joke_t FACTS[] = {
    {"Octopuses have...", "...three hearts and blue blood!"},
    {"Honey never...", "...goes bad. 3000-year-old honey was still good to eat!"},
    {"A day on Venus is...", "...longer than a year on Venus!"},
    {"Bananas are berries, but...", "...strawberries are not!"},
    {"Sharks are older than...", "...trees! Sharks: 400 million years, trees: 350."},
    {"Your " BOARD_NAME " chip runs...", "..." BOARD_MIL " million steps every second!"},
    {"Cows have...", "...best friends and get stressed when apart."},
    {"A group of flamingos is called...", "...a flamboyance!"},
    {"The Eiffel Tower grows...", "...about 15 cm taller in summer (hot metal expands)."},
    {"Wombat poop is...", "...cube-shaped!"},
    {"Light from the Sun takes...", "...about 8 minutes to reach Earth."},
    {"Sloths can hold their breath...", "...longer than dolphins: up to 40 minutes!"},
    {"There are more stars in the universe than...", "...grains of sand on all Earth's beaches."},
    {"A snail can sleep for...", "...three years!"},
    {"Butterflies taste with...", "...their feet!"},
    {"The first computer bug was...", "...a real moth, stuck in a computer in 1947."},
    {"Hot water can freeze...", "...faster than cold water sometimes (the Mpemba effect)."},
    {"An ostrich's eye is...", "...bigger than its brain!"},
    {"Belgium has...", "...more than 1000 kinds of beer and over 2000 chocolate shops!"},
    {"Your heart beats about...", "...100,000 times every day."},
    {"Lightning is...", "...5 times hotter than the surface of the Sun!"},
    {"A blue whale's heart is...", "...as big as a small car."},
};

typedef struct { const char *name; const joke_t *list; int n; unsigned color; } kind_t;
static const kind_t KINDS[] = {
    {"JOKES", JOKES, sizeof(JOKES) / sizeof(JOKES[0]), 0xF5B52E},
    {"RIDDLES", RIDDLES, sizeof(RIDDLES) / sizeof(RIDDLES[0]), 0x5AA9FF},
    {"FUN FACTS", FACTS, sizeof(FACTS) / sizeof(FACTS[0]), 0x55DB9A},
};
#define KIND_N 3

const char *joke_random_line(void)
{
    static char line[200];
    const joke_t *j = &JOKES[esp_random() % KINDS[0].n];
    snprintf(line, sizeof(line), "%s %s", j->q, j->a);
    return line;
}

// word-wrapped text, centered; returns the y under it
static int wrap(int y, const char *s, const font_t *f, uint16_t c, int max_w)
{
    char line[96];
    while (*s)
    {
        int n = 0, last_space = -1;
        while (s[n])
        {
            memcpy(line, s, n + 1);
            line[n + 1] = 0;
            if (gfx_text_width(line, f) > max_w && n > 0) break;
            if (s[n] == ' ') last_space = n;
            n++;
            if (n >= (int)sizeof(line) - 2) break;
        }
        if (s[n] && last_space > 0) n = last_space;
        memcpy(line, s, n);
        line[n] = 0;
        gfx_text_center(SCREEN_W / 2, y, line, f, c);
        y += f == F_BOLD ? 20 : 18;
        s += n;
        while (*s == ' ') s++;
    }
    return y;
}

static void face(int cx, int cy, uint16_t c, bool laughing, int64_t t)
{
    gfx_circle(cx, cy, 18, c);
    if (laughing)
    {
        // squeezed eyes ^ ^ and a big open mouth, shaking a bit
        int s = (t / 80) % 2;
        gfx_triangle(cx - 10, cy - 3 + s, cx - 6, cy - 8 + s, cx - 2, cy - 3 + s, C_BG);
        gfx_triangle(cx + 2, cy - 3 + s, cx + 6, cy - 8 + s, cx + 10, cy - 3 + s, C_BG);
        gfx_circle(cx, cy + 6, 7, C_BG);
        gfx_rect(cx - 7, cy - 1, 15, 7, c);
        gfx_circle(cx + 18, cy - 10 + s, 3, HEX(0x6FC3FF));   // a happy tear
    }
    else
    {
        gfx_circle(cx - 6, cy - 4, 3, C_BG);
        gfx_circle(cx + 6, cy - 4, 3, C_BG);
        gfx_rect(cx - 6, cy + 7, 12, 3, C_BG);
    }
}

void jokes_app(uint16_t accent)
{
    int kind = 0, shown = 0;
    int idx = esp_random() % KINDS[0].n;
    bool reveal = false;
    int64_t reveal_t = 0;
    int tx, ty;
    while (touch_tap(&tx, &ty)) {}
    while (1)
    {
        const kind_t *k = &KINDS[kind];
        uint16_t col = HEX(k->color);
        int64_t t = esp_timer_get_time() / 1000;
        gfx_clear(C_BG);
        // the 3 kinds as tabs
        for (int i = 0; i < KIND_N; i++)
        {
            int w = 98, x = 8 + i * (w + 4);
            gfx_round_rect(x, 4, w, 20, 10, i == kind ? HEX(KINDS[i].color) : C_CARD);
            gfx_text_center(x + w / 2, 7, KINDS[i].name, F_BOLDS, i == kind ? C_BG : C_DIM);
        }
        face(SCREEN_W / 2, 52, col, reveal, t);
        gfx_round_rect(10, 78, SCREEN_W - 20, 136, 14, C_CARD);
        const joke_t *j = &k->list[idx % k->n];
        int y = wrap(90, j->q, F_BOLD, C_BRIGHT, SCREEN_W - 40);
        if (reveal)
        {
            gfx_rect(40, y + 4, SCREEN_W - 80, 1, C_CARD2);
            wrap(y + 12, j->a, F_TEXT, col, SCREEN_W - 40);
        }
        else if ((t / 500) % 2) gfx_text_center(SCREEN_W / 2, 186, "click for the answer", F_SMALL, C_DIM);
        char foot[64];
        snprintf(foot, sizeof(foot), "click: answer   >: next   ^v: kind   C: back   #%d", shown + 1);
        gfx_text_center(SCREEN_W / 2, 222, foot, F_SMALL, C_DIM);
        lcd_flush();

        input_event_t ev = input_poll();
        bool next = false;
        if (ev == EV_SELECT || (touch_tap(&tx, &ty) && ty > 30))
        {
            if (!reveal) { reveal = true; reveal_t = t; }
            else next = true;
        }
        if (ev == EV_RIGHT || ev == EV_LEFT) next = true;
        if (ev == EV_UP || ev == EV_DOWN)
        {
            kind = (kind + (ev == EV_DOWN ? 1 : KIND_N - 1)) % KIND_N;
            next = true;
        }
        if (ev == EV_STOP) return;
        if (next)
        {
            int n = KINDS[kind].n, old = idx;
            do idx = esp_random() % n; while (n > 1 && idx == old);
            reveal = false;
            shown++;
        }
        (void)reveal_t;
        (void)accent;
        vTaskDelay(pdMS_TO_TICKS(15));
    }
}
