#include "theme.h"

/* SPEC §2.2, index matches pf_color_id_t. Night is the default. */
static const uint32_t k_day[17] = {
    0x00EEF2F5, 0x00E1E7EC, 0x00CFD8E0, 0x0093A1AE,
    0x001E2832, 0x0042505E, 0x0053616D, 0x002C6390,
    0x00214F73, 0x00FFFFFF, 0x002E6B45, 0x00A8352E,
    0x00872A24, 0x001D4A6E, 0x00A8352E, 0x00541612,
    0x00FFFFFF
};
static const uint32_t k_night[17] = {
    0x00161B21, 0x00212831, 0x002F3843, 0x004D5965,
    0x00E6EDF3, 0x00B7C3CE, 0x0096A3AF, 0x008EC3E8,
    0x006FA8D0, 0x0012181E, 0x0093CFA5, 0x00F0968C,
    0x00D27A70, 0x00CDE6F7, 0x00BE4A40, 0x006A1E18,
    0x00FFFFFF
};

static int g_night = 1;

void pf_theme_set(int night) { g_night = night ? 1 : 0; }
int pf_theme_is_night(void) { return g_night; }

uint32_t pf_theme_color(int id) {
    if (id < 0 || id > 16) return g_night ? k_night[0] : k_day[0];
    return g_night ? k_night[id] : k_day[id];
}
