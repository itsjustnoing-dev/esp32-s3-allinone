// Funny lines and the little tunes of the Weather Station.
// The lines change every few seconds ("slot" goes up by one each time).
#include "station.h"
#include "sfx.h"

#define N(a) (int)(sizeof(a) / sizeof(a[0]))
static const char *pick(const char *const *list, int n, int slot) { return list[(unsigned)slot % (unsigned)n]; }

// ---------------------------------------------------------------- weather

static const char *const HOT[] = {
    "It's hot! Even the sun wants an ice cream.",
    "Too hot to think. Drink water, human!",
    "My chips are sweating. Please send a fan.",
    "Perfect day to eat ice cream for dinner.",
    "Sunscreen on! Lobster is not a good look.",
};
static const char *const FREEZING[] = {
    "Brrr! Even the penguins are wearing coats.",
    "Freezing! Hot chocolate is now mandatory.",
    "Careful, the sidewalk is an ice rink today.",
    "So cold my pixels are shivering.",
    "Wear two pairs of socks. Trust me.",
};
static const char *const SUNNY[] = {
    "Sunny! Go outside, the sky is free today.",
    "The sun showed up for work. Did you?",
    "Sunglasses mode: ON.",
    "Blue sky detected. Mood +10.",
    "Great weather. The clouds took a day off.",
};
static const char *const NIGHT[] = {
    "Clear night - count the stars, I'll wait.",
    "The moon is on night shift today.",
    "Shh... the weather is sleeping.",
    "Nice night. Bedtime soon, right?",
};
static const char *const PARTLY[] = {
    "Sun and clouds are playing hide and seek.",
    "A bit of sun, a bit of cloud. Fair deal.",
    "The clouds can't decide. Neither can I.",
    "50% sun, 50% cloud, 100% fine.",
};
static const char *const CLOUDY[] = {
    "Grey sky. The sun is buffering...",
    "Cloudy. The sky forgot to charge itself.",
    "The clouds called a meeting. No sun invited.",
    "Grey outside? Make it colourful inside!",
};
static const char *const FOG[] = {
    "Foggy! The world is in low-resolution mode.",
    "Can't see a thing. Is the world still there?",
    "Fog: nature's way of saying 'loading...'",
};
static const char *const DRIZZLE[] = {
    "Drizzle: rain that can't be bothered.",
    "Tiny raindrops. Annoying, but tiny.",
    "The sky is sneezing a little.",
};
static const char *const RAIN[] = {
    "Rain! Ducks love this. Do you?",
    "Umbrella time. Don't forget it at school!",
    "The sky is crying. Bring a tissue (umbrella).",
    "Perfect weather for games inside.",
    "Puddle-jumping level: expert.",
};
static const char *const SNOW[] = {
    "SNOW! Snowball fight - you vs. everyone!",
    "Time to build a snowman. Name him Bob.",
    "The world got a white blanket today.",
    "Snow day? One can only hope...",
};
static const char *const STORM[] = {
    "Thunder! Stay inside, I'll keep watch.",
    "Storm! Unplug the WiFi... wait, no, not me!",
    "The sky is playing the drums today.",
    "Lightning: nature's camera flash.",
};

const char *fun_weather(int code, float temp, bool day, int slot)
{
    if (code >= 95) return pick(STORM, N(STORM), slot);
    if ((code >= 71 && code <= 77) || code == 85 || code == 86) return pick(SNOW, N(SNOW), slot);
    if ((code >= 61 && code <= 67) || (code >= 80 && code <= 82)) return pick(RAIN, N(RAIN), slot);
    if (code >= 51 && code <= 57) return pick(DRIZZLE, N(DRIZZLE), slot);
    if (code == 45 || code == 48) return pick(FOG, N(FOG), slot);
    if (temp >= 28) return pick(HOT, N(HOT), slot);
    if (temp <= 0) return pick(FREEZING, N(FREEZING), slot);
    if (code <= 1) return day ? pick(SUNNY, N(SUNNY), slot) : pick(NIGHT, N(NIGHT), slot);
    if (code == 2) return pick(PARTLY, N(PARTLY), slot);
    return pick(CLOUDY, N(CLOUDY), slot);
}

// ---------------------------------------------------------------- the room (DHT11)

const char *fun_room(float t, float h, int slot)
{
    static const char *const COLD[] = {"Your room is a fridge. Close the window!", "Cold in here! Blanket time.",
                                       "I can see my breath... and I don't breathe."};
    static const char *const WARM[] = {"Your room is a sauna. Open a window!", "Hot in here! Is the PC on fire?",
                                       "Warm room. Perfect for a cat nap."};
    static const char *const DRY[] = {"The air is dry like a cracker.", "Dry air! Drink some water.",
                                      "So dry even the dust is thirsty."};
    static const char *const WET[] = {"Humid! It's like living in a cloud.", "Damp air - let some fresh air in.",
                                      "Humid in here. Are you boiling pasta?"};
    static const char *const OK[] = {"Your room feels just right.", "Perfect room. 10/10, would sit here.",
                                     "Comfy! Great for homework... or games.", "Room status: cosy."};
    if (t < 17) return pick(COLD, N(COLD), slot);
    if (t > 26) return pick(WARM, N(WARM), slot);
    if (h < 30) return pick(DRY, N(DRY), slot);
    if (h > 65) return pick(WET, N(WET), slot);
    return pick(OK, N(OK), slot);
}

// ---------------------------------------------------------------- WiFi

const char *fun_offline(int slot)
{
    static const char *const L[] = {
        "No WiFi... I'm just a thermometer now.",
        "Without WiFi I can't see the clouds.",
        "Offline. Is this what the 90s felt like?",
        "The internet misses you. Probably.",
        "Tip: connect once, I'll remember it.",
    };
    return pick(L, N(L), slot);
}

const char *fun_scanning(int slot)
{
    static const char *const L[] = {"Sniffing the air for WiFi...", "Asking every router nicely...",
                                    "Counting the invisible waves...", "Looking for free WiFi... just kidding."};
    return pick(L, N(L), slot);
}

const char *fun_connecting(int slot)
{
    static const char *const L[] = {"Knocking on the router's door...", "Whispering the password...",
                                    "Shaking hands with the router...", "Asking for an IP address...",
                                    "Almost there... probably."};
    return pick(L, N(L), slot);
}

const char *fun_wrong_password(int slot)
{
    static const char *const L[] = {"The router said: nope.", "Not the magic word!", "Close... but no cookie."};
    return pick(L, N(L), slot);
}

const char *fun_connected(int slot)
{
    static const char *const L[] = {"Hello, internet!", "The clouds can see me now!", "WiFi acquired. Weather next!"};
    return pick(L, N(L), slot);
}

const char *fun_signal(int rssi)
{
    if (rssi > -55) return "Signal: amazing. The router is right here!";
    if (rssi > -67) return "Signal: good. Nice and stable.";
    if (rssi > -77) return "Signal: okay. Don't go too far away.";
    return "Signal: weak. Move closer to the router!";
}

// ---------------------------------------------------------------- tunes

static const int T_SUN[] = {784, 70, 988, 70, 1175, 70, 1568, 160, 0};
static const int T_CLOUD[] = {659, 110, 587, 110, 523, 180, 0};
static const int T_RAIN[] = {1319, 45, -1, 40, 1047, 45, -1, 40, 880, 45, -1, 40, 698, 45, -1, 40, 587, 90, 0};
static const int T_SNOW[] = {2093, 40, -1, 60, 1760, 40, -1, 60, 2349, 40, -1, 60, 1976, 80, 0};
static const int T_STORM[] = {98, 140, 82, 160, 73, 260, -1, 80, 1568, 20, 0};
static const int T_NIGHT[] = {523, 140, 659, 140, 784, 260, 0};

void tune_weather(int code, bool day)
{
    if (code >= 95) sfx_play(T_STORM);
    else if ((code >= 71 && code <= 77) || code == 85 || code == 86) sfx_play(T_SNOW);
    else if (code >= 51 && code <= 82) sfx_play(T_RAIN);
    else if (code <= 1) sfx_play(day ? T_SUN : T_NIGHT);
    else sfx_play(T_CLOUD);
}

static const int T_HELLO[] = {523, 70, 784, 70, 1047, 140, 0};
static const int T_CONNECTED[] = {523, 80, 659, 80, 784, 80, 1047, 200, 0};
static const int T_OFFLINE[] = {784, 90, 523, 160, 0};
static const int T_WRONG[] = {330, 130, 262, 260, 0};
static const int T_CUCKOO[] = {659, 170, -1, 70, 523, 300, 0};

void tune_hello(void) { sfx_play(T_HELLO); }
void tune_connected(void) { sfx_play(T_CONNECTED); }
void tune_offline(void) { sfx_play(T_OFFLINE); }
void tune_wrong(void) { sfx_play(T_WRONG); }
void tune_cuckoo(int times)
{
    for (int i = 0; i < times; i++) sfx_play(T_CUCKOO);
}
void snd_swipe(int dir) { sfx_tone(dir > 0 ? 600 : 900, 14); sfx_tone(dir > 0 ? 900 : 600, 18); }
void snd_move(void) { sfx_tone(660, 10); }
void snd_select(void) { sfx_tone(880, 35); }
void snd_back(void) { sfx_tone(520, 30); }
void snd_key(void) { sfx_tone(1400, 8); }
void snd_delete(void) { sfx_tone(380, 22); }
