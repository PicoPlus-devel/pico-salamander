/*
 * picoSalamander - Salamander, Lifeforce and the games on the boards of the same
 * family (Nemesis, Gradius, TwinBee, Galactic Warriors, Black Panther; Konami,
 * 1985-1987) for RP2350 boards with HSTX video output.
 *
 * Boots the pico_shared framework, finds the ROM sets on the SD card, and runs
 * the board (salamand/) one frame per display frame. The core is plain C
 * shared with the host harness in hosttest/; this file wires it to the
 * display, audio and controller drivers and to the settings menu.
 *
 * Like the other arcade games of this family there is no ROM browser:
 *   - menu() is never called; only the settings menu is used (SELECT + START, or SELECT alone
 *     outside a game).
 *   - each set is read from its own folder under /roms/arcade (sal_sets.c):
 *     SALAMAND (MAME's salamand.zip, merged, or a split clone zip; version D, J
 *     and the Tecfri licence all play), LIFEFRCE (lifefrce.zip; the US and
 *     Japanese versions), NEMESIS and so on, as zips or unzipped. With more
 *     than one on the card a small menu chooses; its Quit game returns there.
 *   - TwinBee was made for a monitor on its side: see presentTurned() and the
 *     Tate mode setting, which the other games do not show.
 *   - the machine's data (688 KB) does not fit in SRAM. It is built in PSRAM
 *     at every start; on a board without PSRAM it is copied into flash once
 *     (see "The flash store").
 *
 * The board runs at 384 MHz, as pico-outrun does: the 68000, the drawing and
 * the controllers on core0, the sound board on core1 between the display's
 * interrupts.
 *
 * Built from pico-1943's main.cpp.
 */

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <malloc.h>

#include "pico/stdlib.h"
#include "hardware/vreg.h"
#include "hardware/watchdog.h"

#include "ff.h"
#include "tusb.h"

#include "FrensHelpers.h"
#include "pico/rand.h"
// pico-bootLoader attract mode may start this application with a random one of these sets
// (bootloader builds only, see pico_shared/attract.h).
FRENS_ATTRACT_DIRS("/roms/arcade/SALAMAND|/roms/arcade/LIFEFRCE|/roms/arcade/NEMESIS|/roms/arcade/GRADIUS|"
                   "/roms/arcade/TWINBEE|/roms/arcade/GWARRIOR|/roms/arcade/BLKPNTHR");
#include "FrensFonts.h"
#include "carousel.h"
#include "carousel_art.h"
#include "arcade_ui.h"
#include "gamepad.h"
#include "gpio_gamepad.h"
#include "pwm_audio.h"
#include "menu.h"
#include "menu_settings.h"
#include "nespad.h"
#include "settings.h"
#include "vumeter.h"
#include "wiipad.h"

#include "sal.h"
#include "sal_input.h"
#include "sal_store.h"

#if !HSTX
#error "picoSalamander needs a board with HSTX video output"
#endif

// 384 MHz at 1.35 V on every board: 8 x 48 MHz, so USB runs from PLL_SYS and
// PLL_USB is the 126 MHz HSTX clock (pico_shared's setClocksAndStartStdio).
// Fixed: the Overclock entry of the settings menu is not offered.
#define SAL_CLOCKFREQ_KHZ 384000
#define SAL_VOLTAGE VREG_VOLTAGE_1_35

// Must be a power of two (util::RingBuffer asserts it). It holds the audio
// cushion (see pushAudio()) plus a whole frame of 735 samples. The I2S ring of
// pico_shared is given the same size in CMakeLists.txt.
#define AUDIOBUFFERSIZE 2048

#define SAMPLERATE 44100
#define SAMPLES_PER_FRAME (SAMPLERATE / 60) // 735

#define ROMROOT "/roms/arcade"
#define SAVEDIR GAMESAVEDIR "/SALAMANDER" // the game chosen last and the DIP switches
#define LASTSET_FILE SAVEDIR "/LASTSET.TXT"

// 1: print the time spent per part of a frame over the serial console every
// 5 seconds. For measuring a board.
#ifndef SAL_FRAME_STATS
#define SAL_FRAME_STATS 0
#endif

// The carousel never starts a game by itself (0).
#define CHOOSER_TIMEOUT_FRAMES 0

// Output gains in Q8 (256 = unity). The board's mix peaks at about half of
// full scale; the I2S DAC drives the amplifier or headphones directly and gets
// a quarter, as in pico-galagino.
#ifndef DVI_AUDIO_GAIN_Q8
#define DVI_AUDIO_GAIN_Q8 256
#endif
#ifndef EXT_AUDIO_GAIN_Q8
#define EXT_AUDIO_GAIN_Q8 64
#endif

// SRAM the core keeps while a set runs (sal_mem_t): a fixed arena, so that its
// cost shows at link time, with room for all that Salamander, Lifeforce,
// Nemesis and Black Panther need: the sound board, its tables and the pages of
// the program ROM they run most from. The board of the other games has more
// RAM: see coreAlloc().
#ifndef SAL_ARENA_SIZE
#define SAL_ARENA_SIZE (41 * 1024)
#endif

// The heap a running set leaves alone. With PSRAM little needs to come from the
// heap. Without, the settings menu has what freeSoundSlots() gives back.
#define HEAP_KEPT_PSRAM (16 * 1024)
#define HEAP_KEPT_NO_PSRAM (2 * 1024)

// The picture, 256x224, in the middle of the 320x240 canvas, drawn in bands
// of DRAW_BAND rows (see presentFrame()).
#define PIC_X ((SCREENWIDTH - SAL_W) / 2)
#define PIC_Y ((SCREENHEIGHT - SAL_H) / 2)
#define DRAW_BAND 16

// A turned picture (TwinBee's) is drawn in bands of this many of its own rows
// into a buffer, and turned from there: see presentTurned().
#define TURN_BAND 4

#if FRENS_LCD
// HDMI reads a row just after it has been drawn; the SPI LCD (FRENS_LCD) reads
// the framebuffer at any moment, a column at a time. A band drawn straight into
// the framebuffer, layer by layer, would show half drawn there (little blocks
// without the layers in front), so on the LCD a band is drawn here and copied
// into the framebuffer in whole rows.
static uint16_t __attribute__((aligned(4))) bandBuf[DRAW_BAND * SAL_W];
static uint16_t *const turnBuf = bandBuf;
#else
static uint16_t *turnBuf; // for a set that needs it, from startSet()
#endif

static bool audioPending = false; // a frame's sound is made (or being made), not pushed yet

// The sound board on core1: core1 only feeds the display from DMA interrupts
// and runs a background task in between (pico_shared's
// video_output_set_background_task), so the sound board runs there, a frame
// at a time: core0 runs the main CPU's frame and posts its latch writes and
// interrupts, core1 makes the frame's sound, and core0 pushes it two frames
// later: the sound board takes up to 7 ms of a frame, and core0 must never
// wait for it at the start of a frame, when the display is to be fed.
extern "C" void video_output_set_background_task(void (*task)(void));

// What the board is showing.
enum class State
{
    NoSets,  // no SD card, or no complete ROM set: what is missing
    Chooser, // both sets are there: which one
    Game,    // a set is running
    Failed,  // a set could not be started: the reason, until a button
};
static State state = State::NoSets;

static bool sdOk = false;
static int available[SAL_SET_COUNT]; // per set: the variant that can be played, or -1
static int navailable = 0;
static sal_files_t probed[SAL_SET_COUNT];
static int running = -1;
static bool showSettings = false;
static uint32_t fps = 0;
static uint64_t lastFrameUs = 0;
static sal_pads_t pads;

// ---------------------------------------------------------------------------
// Settings menu wiring.
//
// Positional, indexed by MenuSettingsIndex - append only, never reorder.
// 1 = shown, 0 = hidden, -1 = never shown. 0 and -1 differ only for Exit, Save/
// Restore state and Reset, which the in-game menu shows unless they are -1.
// C++ designated initializers may not skip members, so every entry up to the
// last one used is listed.
//
// Tables: in a game, with more than one set on the card "Quit game" returns to
// the set menu, with one there is nothing to quit to; and outside a game. The
// games made for a monitor on its side (TwinBee) have the Tate mode setting.
// ---------------------------------------------------------------------------
#define SAL_VISIBILITY(canQuit, runs, vertical)                                         \
    {                                                                                   \
        [MOPT_EXIT_GAME] = (canQuit) ? 1 : -1, /* back to the set menu */               \
        [MOPT_RESET_GAME] = (runs) ? 1 : -1,                                            \
        [MOPT_REBOOT_TO_LOADER] = BOOTLOADER_BUILD, /* the bootloader's picker */       \
        [MOPT_SAVE_RESTORE_STATE] = -1,             /* no save states */                \
        [MOPT_SCREENMODE] = 1,                                                          \
        [MOPT_SCANLINES] = 0, /* covered by the screen modes */                         \
        [MOPT_SCANLINE_TYPE] = 1,                                                       \
        [MOPT_FPS_OVERLAY] = 1,                                                         \
        [MOPT_AUDIO_ENABLE] = 1,                                                        \
        [MOPT_FRAMESKIP] = 0,                                                           \
        [MOPT_DISPLAY_MODE] = ENABLEDVI,                                                \
        [MOPT_EXTERNAL_AUDIO] = EXT_AUDIO_IS_ENABLED,                                   \
        [MOPT_FONT_COLOR] = 1,                                                          \
        [MOPT_FONT_BACK_COLOR] = 1,                                                     \
        [MOPT_FRUITJAM_VUMETER] = ENABLE_VU_METER,                                      \
        [MOPT_VOLUME_CONTROL] = FRENS_VOLUME_CONTROL,                                   \
        [MOPT_DMG_PALETTE] = 0,            /* Game Boy */                               \
        [MOPT_BORDER_MODE] = 0,            /* Game Boy */                               \
        [MOPT_RAPID_FIRE_ON_A] = 0,                                                     \
        [MOPT_RAPID_FIRE_ON_B] = 1,        /* NES B: shoot */                           \
        [MOPT_AUTO_INSERT_FDS_DISK_A] = 0, /* Famicom Disk System */                    \
        [MOPT_AUTO_SWAP_FDS_DISK] = 0,     /* Famicom Disk System */                    \
        [MOPT_FDS_DISK_SWAP] = 0,          /* Famicom Disk System */                    \
        [MOPT_OVERCLOCK] = 0,              /* the clock is fixed (see above) */         \
        [MOPT_FM_AUDIO] = 0,               /* Master System YM2413 */                   \
        [MOPT_ENTER_BOOTSEL_MODE] = 1,                                                  \
        [MOPT_CONTROLLER_TEST] = 1,                                                     \
        [MOPT_RECENT_GAMES] = 0,  /* ROM browser only */                                \
        [MOPT_USB_DRIVE_MODE] = 0, /* shown regardless: FRENS_FORCE_USB_MSC_IN_SETTINGS */ \
        [MOPT_CASSETTE] = 0,      /* TI-99/4A */                                        \
        [MOPT_DISK] = 0,          /* TI-99/4A */                                        \
        [MOPT_SERIAL_KEYBOARD] = 0, /* TI-99/4A */                                      \
        [MOPT_SPRITE_LIMIT] = 0,  /* NES */                                             \
        [MOPT_MENU_OVERSCAN] = 0, /* shown regardless: listed below the menu colors */  \
        [MOPT_GENESIS_PAD] = 0,   /* Genesis */                                         \
        [MOPT_NES_PALETTE] = 0,   /* NES */                                             \
        [MOPT_BUTTON_LAYOUT] = 1, /* NES or SNES: pads with four face buttons */        \
        [MOPT_TATE_MODE] = (vertical), /* TwinBee */                                    \
        [MOPT_DISABLE_PSRAM] = 2, /* in-game: the only menu there is */                 \
        [MOPT_DATE_TIME] = 0,     /* ROM browser only */                                \
        [MOPT_TEAR_FREE] = 0,                                                           \
        [MOPT_REBOOT] = 0,        /* shown regardless */                                \
        [MOPT_BOX_ART] = !(runs), /* pictures in the list of games */                   \
        [MOPT_MENU_TUNE] = 1,     /* no ROM browser that offers it */                   \
    }

static const int8_t visibilityQuit[2][MOPT_COUNT] = {SAL_VISIBILITY(1, 1, 0), SAL_VISIBILITY(1, 1, 1)}; // [vertical]
static const int8_t visibilityOnly[2][MOPT_COUNT] = {SAL_VISIBILITY(0, 1, 0), SAL_VISIBILITY(0, 1, 1)};
static const int8_t visibilityList[MOPT_COUNT] = SAL_VISIBILITY(0, 0, 0);

// The 8:7 modes stretch NES pixels; Salamander's are square-ish, so only the
// 1:1 modes are offered.
const uint8_t g_available_screen_modes_sal[] = {
    0, // SCANLINE_8_7
    0, // NOSCANLINE_8_7
    1, // SCANLINE_1_1
    1, // NOSCANLINE_1_1
};

// ---------------------------------------------------------------------------
// Framebuffer access: a contiguous 16-bit RGB555 buffer of 320x240 pixels.
// Except for a game made for a monitor on its side, with Tate mode off: there
// the canvas is as tall as the picture, TALL_W x 256, and the driver scales its
// rows to the lines of the display (hstx_setFrameSize), as in pico-1943. The
// picture sits in the middle, between columns of 16 pixels.
// ---------------------------------------------------------------------------
#define TALL_W 256
#define TALL_H SAL_W
static_assert(TALL_W * TALL_H <= SCREENWIDTH * SCREENHEIGHT, "the tall canvas must fit the framebuffer");
static int fbWidth = SCREENWIDTH; // the canvas, and its stride
static int fbHeight = SCREENHEIGHT;

// Switches between the 320x240 canvas and the tall one. Returns true when it
// changed, which leaves the screen black.
static bool setTallCanvas(bool tall)
{
    const int w = tall ? TALL_W : SCREENWIDTH;
    const int h = tall ? TALL_H : SCREENHEIGHT;
    if (w == fbWidth && h == fbHeight)
        return false;
    // read with the other stride, the old picture would show as noise
    memset(hstx_getframebuffer(), 0, SCREENWIDTH * SCREENHEIGHT * sizeof(uint16_t));
    if (!hstx_setFrameSize(w, h))
        panic("hstx_setFrameSize(%d, %d) failed\n", w, h);
    fbWidth = w;
    fbHeight = h;
    return true;
}

// The 320x240 canvas for the settings menu, with the picture of the game on it:
// it stays visible behind the menu. Right after the display has shown a whole
// picture: this takes about as long as it is blanked then, a millisecond.
static void menuCanvas()
{
    if (fbWidth == SCREENWIDTH && fbHeight == SCREENHEIGHT)
        return;
    Frens::waitForVSync();
    if (!hstx_setFrameSize(SCREENWIDTH, SCREENHEIGHT))
        panic("hstx_setFrameSize(%d, %d) failed\n", SCREENWIDTH, SCREENHEIGHT);
    ArcadeUi::toMenuCanvas((uint16_t *)hstx_getframebuffer(), fbWidth, fbHeight);
    fbWidth = SCREENWIDTH;
    fbHeight = SCREENHEIGHT;
}

static inline uint16_t *fbLine(int line)
{
    return hstx_getlineFromFramebuffer(line);
}

static inline uint16_t rgb(uint8_t r, uint8_t g, uint8_t b)
{
    return (uint16_t)(((r >> 3) << 10) | ((g >> 3) << 5) | (b >> 3));
}

// ---------------------------------------------------------------------------
// Text on the framebuffer, for the FPS overlay; the pages and the game list
// are pico_shared's (arcade_ui.h, carousel.h), in the graphical menu's look.
// ---------------------------------------------------------------------------
// col/row in 8x8 cells of the canvas (40x30); col < 0 centres the text.
static void overlayText(int col, int row, const char *s, uint16_t fg, uint16_t bg)
{
    const int cols = fbWidth / FONT_CHAR_WIDTH;
    const int len = (int)strlen(s);
    if (col < 0)
        col = (len < cols) ? (cols - len) / 2 : 0;
    for (int i = 0; i < len && col + i < cols; i++)
    {
        char c = s[i];
        if (c < FONT_FIRST_ASCII || c >= FONT_FIRST_ASCII + FONT_N_CHARS)
            c = ' ';
        for (int line = 0; line < FONT_CHAR_HEIGHT; line++)
        {
            uint16_t *dst = fbLine(row * FONT_CHAR_HEIGHT + line) + (col + i) * FONT_CHAR_WIDTH;
            // leftmost pixel in the low bit
            char slice = getcharslicefrom8x8font(c, line);
            for (int bit = 0; bit < FONT_CHAR_WIDTH; bit++, slice >>= 1)
                *dst++ = (slice & 1) ? fg : bg;
        }
    }
}

#define PROGRAM "picoSalamander"

static void setDir(int set, char *buf, size_t n)
{
    snprintf(buf, n, ROMROOT "/%s", sal_sets[set].folder);
}

// No SD card, or no complete ROM set: the folders, and what is missing.
static const char NO_SETS_MORE[] = ", with USB drive mode";
static void drawNoSetsScreen()
{
    char buf[48];
    int row = 3;

    ArcadeUi::page(PROGRAM);
    ArcadeUi::settingsLine(NO_SETS_MORE);
    if (!sdOk)
    {
        ArcadeUi::text(1, row++, "No SD card found.", MenuGfx::WARN);
    }
    else
    {
        ArcadeUi::text(1, row++, "No complete ROM set found.", MenuGfx::WARN);
        row++;
        ArcadeUi::text(1, row++, "Copy MAME's zip of a game, or its files,", MenuGfx::TEXT);
        ArcadeUi::text(1, row++, "to its folder in " ROMROOT ":", MenuGfx::TEXT);
        for (int s = 0; s < SAL_SET_COUNT; s++)
        {
            snprintf(buf, sizeof(buf), "%-9s %s.zip", sal_sets[s].folder, sal_sets[s].mameset);
            ArcadeUi::text(3, row++, buf, MenuGfx::FOLDER);
        }
        for (int s = 0; s < SAL_SET_COUNT && row < 24; s++)
        {
            if (!probed[s])
                continue;
            // a set partly there: what it lacks
            const sal_set_info_t *si = &sal_sets[s];
            const int v = sal_variant_nearest((sal_set_id_t)s, probed[s]);
            const sal_files_t missing = sal_variant_files((sal_set_id_t)s, v) & ~probed[s];
            row++;
            snprintf(buf, sizeof(buf), "%s lacks:", si->folder);
            ArcadeUi::text(1, row++, buf, MenuGfx::TEXT);
            int shown = 0, n = 0;
            for (int i = 0; i < si->nfiles; i++)
            {
                if (!(missing & ((sal_files_t)1 << i)))
                    continue;
                n++;
                if (shown < 6 && row < 25)
                {
                    snprintf(buf, sizeof(buf), "  %s", si->files[i].name);
                    ArcadeUi::text(1, row++, buf, MenuGfx::FOLDER);
                    shown++;
                }
            }
            if (n > shown && row < 25)
            {
                snprintf(buf, sizeof(buf), "  ...and %d more", n - shown);
                ArcadeUi::text(1, row++, buf, MenuGfx::TEXT);
            }
        }
    }
}

// A set whose files looked complete could not be started.
static void drawFailedScreen(int set, const char *why)
{
    ArcadeUi::failed(PROGRAM, sal_sets[set].title, why);
}

// A set is about to be copied into flash: the board restarts for it.
static void drawCopyScreen(int set)
{
    ArcadeUi::page(PROGRAM);
    ArcadeUi::text(1, 9, sal_sets[set].title, MenuGfx::ACCENT);
    ArcadeUi::text(1, 11, "runs from flash. Its ROM set is copied", MenuGfx::TEXT);
    ArcadeUi::text(1, 12, "there once: the board restarts and", MenuGfx::TEXT);
    ArcadeUi::text(1, 13, "copies it, in less than a minute.", MenuGfx::TEXT);
}

// ---------------------------------------------------------------------------
// The set menu, when both sets are on the card.
// ---------------------------------------------------------------------------

static int readLastSet()
{
    FIL *fil = (FIL *)Frens::f_malloc(sizeof(FIL));
    int set = 0;
    char c = '0';
    UINT br = 0;
    if (fil && f_open(fil, LASTSET_FILE, FA_READ) == FR_OK)
    {
        if (f_read(fil, &c, 1, &br) == FR_OK && br == 1 && c >= '0' && c < '0' + SAL_SET_COUNT)
            set = c - '0';
        f_close(fil);
    }
    Frens::f_free(fil);
    return set;
}

static void writeLastSet(int set)
{
    if (!sdOk || readLastSet() == set)
        return;
#if FRENS_ATTRACT_APP
    if (Frens::attractActive())
        return; // attract mode's pick, not the player's
#endif
    f_mkdir(GAMESAVEDIR);
    f_mkdir(SAVEDIR);
    FIL *fil = (FIL *)Frens::f_malloc(sizeof(FIL));
    const char c = (char)('0' + set);
    UINT bw = 0;
    if (fil && f_open(fil, LASTSET_FILE, FA_WRITE | FA_CREATE_ALWAYS) == FR_OK)
    {
        f_write(fil, &c, 1, &bw);
        f_close(fil);
    }
    Frens::f_free(fil);
}

// The set menu is pico_shared's game carousel: the title screen of each set
// (carousel_art.c, from tools/carousel_frames.sh and pico_shared/tools/
// mkcarousel.py) with its title and version.
static const uint16_t *const carouselPics[] = {CAROUSEL_ART_TABLE(CAROUSEL_PIC)};
static_assert(sizeof(carouselPics) / sizeof(carouselPics[0]) == SAL_SET_COUNT, "a picture per set");

static bool carouselListed(int s) { return available[s] >= 0; }
static const uint16_t *carouselPicture(int s) { return carouselPics[s]; }
static const char *carouselTitle(int s) { return sal_sets[s].title; }
static const char *carouselSubtitle(int s) { return sal_sets[s].variant_name[available[s]]; }

static const CarouselPort carousel = {"picoSalamander", SAL_SET_COUNT, CHOOSER_TIMEOUT_FRAMES, carouselListed,
                                      carouselPicture, carouselTitle, carouselSubtitle, fbLine};

// The pad as the carousel's buttons
static uint32_t carouselButtons(uint32_t p)
{
    uint32_t b = 0;
    if (p & SAL_PAD_UP)
        b |= CAROUSEL_UP;
    if (p & SAL_PAD_DOWN)
        b |= CAROUSEL_DOWN;
    if (p & SAL_PAD_LEFT)
        b |= CAROUSEL_LEFT;
    if (p & SAL_PAD_RIGHT)
        b |= CAROUSEL_RIGHT;
    if (p & (SAL_PAD_A | SAL_PAD_START))
        b |= CAROUSEL_PLAY;
    if (p & ~(uint32_t)(SAL_PAD_UP | SAL_PAD_DOWN | SAL_PAD_LEFT | SAL_PAD_RIGHT | SAL_PAD_A | SAL_PAD_START))
        b |= CAROUSEL_OTHER;
    return b;
}

// ---------------------------------------------------------------------------
// ROM loading through FatFs
// ---------------------------------------------------------------------------
static int ffListDir(void *ctx, const char *dir, sal_dir_cb cb, void *arg)
{
    (void)ctx;
    DIR *d = (DIR *)Frens::f_malloc(sizeof(DIR));
    FILINFO *fno = (FILINFO *)Frens::f_malloc(sizeof(FILINFO));
    int ok = 0;
    if (d && fno && f_opendir(d, dir) == FR_OK)
    {
        ok = 1;
        while (f_readdir(d, fno) == FR_OK && fno->fname[0])
            cb(arg, fno->fname, (uint32_t)fno->fsize, (fno->fattrib & AM_DIR) ? 1 : 0);
        f_closedir(d);
    }
    Frens::f_free(fno);
    Frens::f_free(d);
    return ok;
}

static void *ffOpen(void *ctx, const char *path)
{
    (void)ctx;
    FIL *fil = (FIL *)Frens::f_malloc(sizeof(FIL));
    if (fil && f_open(fil, path, FA_READ) == FR_OK)
        return fil;
    Frens::f_free(fil);
    return nullptr;
}

static uint32_t ffSize(void *ctx, void *file)
{
    (void)ctx;
    return (uint32_t)f_size((FIL *)file);
}

static int ffReadAt(void *ctx, void *file, uint32_t ofs, void *buf, uint32_t len)
{
    (void)ctx;
    UINT br = 0;
    if (f_lseek((FIL *)file, ofs) != FR_OK || f_read((FIL *)file, buf, len, &br) != FR_OK)
        return -1;
    return (int)br;
}

static void ffClose(void *ctx, void *file)
{
    (void)ctx;
    f_close((FIL *)file);
    Frens::f_free(file);
}

// The loader's scratch buffers go where f_malloc puts them: PSRAM, or the SRAM
// heap on a board without.
static void *ffAlloc(void *ctx, uint32_t size)
{
    (void)ctx;
    return Frens::f_malloc(size);
}

static void ffFree(void *ctx, void *p)
{
    (void)ctx;
    Frens::f_free(p);
}

static const sal_io_t romIo = {nullptr, ffListDir, ffOpen, ffSize, ffReadAt, ffClose, ffAlloc, ffFree};

// The screen while a set loads from the SD card: its title, its version and a
// bar. It returns the romIo of that load, which fills the bar file by file.
struct Loading
{
    uint32_t done, total;
};

static void ffLoaded(void *ctx, uint32_t size)
{
    Loading *l = (Loading *)ctx;
    l->done += size;
    ArcadeUi::loadingBar(l->done, l->total);
}

static sal_io_t drawLoadingScreen(int set, int v, Loading &l)
{
    const sal_files_t files = sal_variant_files((sal_set_id_t)set, v);
    l = {0, 0};
    for (int i = 0; i < sal_sets[set].nfiles; i++)
        if (files & ((sal_files_t)1 << i))
            l.total += sal_sets[set].files[i].size;
    ArcadeUi::loading(sal_sets[set].title, sal_sets[set].variant_name[v]);
    sal_io_t io = romIo;
    io.ctx = &l;
    io.loaded = ffLoaded;
    return io;
}

// ---------------------------------------------------------------------------
// Memory: the arena (SRAM) and PSRAM
// ---------------------------------------------------------------------------
static uint8_t __attribute__((aligned(8))) arena[SAL_ARENA_SIZE];
static uint32_t arenaUsed = 0;

// What the running set has from the heap and from PSRAM, besides the arena.
static void *coreBlocks[20];
static int ncoreBlocks = 0;
static uint32_t coreSram = 0, corePsram = 0;

extern "C" void *__real_malloc(size_t size); // the SDK's malloc() panics when there is no room

static void *coreBlock(void *p)
{
    if (p)
        coreBlocks[ncoreBlocks++] = p;
    return p;
}

// From the SRAM heap, whatever is kept of it.
static void *heapAlloc(uint32_t size)
{
    void *p = coreBlock(__real_malloc(size));
    if (p)
        coreSram += size;
    return p;
}

// The memory a set keeps while it runs, see sal_mem_t: from the arena while it
// lasts, then the SRAM heap, and then PSRAM for the RAM that may be slower. The
// core asks for what it uses most first.
static void *coreAlloc(uint32_t size, sal_mem_t kind)
{
    size = (size + 3) & ~3u;
    if (arenaUsed + size <= sizeof(arena))
    {
        void *p = arena + arenaUsed;
        arenaUsed += size;
        coreSram += size;
        return p;
    }
    if (ncoreBlocks == sizeof(coreBlocks) / sizeof(coreBlocks[0]))
        return nullptr;
    const bool psram = Frens::isPsramEnabled();
    const uint32_t kept = psram || kind == SAL_MEM_SPARE ? HEAP_KEPT_PSRAM : HEAP_KEPT_NO_PSRAM;
    if ((uint32_t)mallinfo().fordblks >= size + kept)
        if (void *p = heapAlloc(size))
            return p;
    if (!psram || kind != SAL_MEM_RAM)
        return nullptr;
    corePsram += size;
    return coreBlock(Frens::f_malloc(size));
}

// No set runs any more: its memory back.
static void freeCore()
{
    sal_stop();
    while (ncoreBlocks > 0)
    {
        // with PSRAM f_free() only takes what f_malloc() gave, not a block from the SRAM heap
        void *p = coreBlocks[--ncoreBlocks];
        if ((uintptr_t)p >= SRAM_BASE)
            free(p);
        else
            Frens::f_free(p);
    }
    arenaUsed = 0;
    coreSram = corePsram = 0;
#if !FRENS_LCD
    turnBuf = nullptr;
#endif
}

static void *psramAlloc(uint32_t size)
{
    return Frens::f_malloc(size);
}

static void psramFree(void *p)
{
    Frens::f_free(p);
}

// ---------------------------------------------------------------------------
// The flash store (boards without PSRAM).
//
// The machine's data is built in flash there; see salamand/sal_store.c. A set
// is copied the first time it is started: startSet() notes it in a watchdog
// scratch register and restarts the board, and initAll() runs prepareFlash()
// once the SD card is mounted, before the display starts, so flash is erased
// and programmed with nothing else running, and the framebuffer is free for the
// copy. main() then starts the set at once.
//
// The store is the flash pico_shared sets aside for roms on such boards, after
// the program (ROM_FILE_ADDR, maxRomSize), as large as the chip itself
// reports; CMakeLists.txt sets PICO_FLASH_SIZE_BYTES to 16 MB so that the
// SDK's flash functions accept every offset of a larger chip.
//
// scratch[0..1]: picoSalamander's own (the SDK uses 4..7 to reboot, pico_shared
// 6 and 7 for pico-bootLoader). They survive the watchdog restart, also when
// pico-bootLoader resumes the application, and are cleared by a power cycle.
// The restart is made with watchdog_enable(): pico-bootLoader resumes the
// application only after that. initAll() takes the same mark for a ROM picked
// in pico_shared's browser, and flashes the ROM that browser picked last (of
// any emulator) right where the store is; main() clears the mark before
// initAll() (clearRestartMark()).
// ---------------------------------------------------------------------------
static constexpr uint32_t PENDING_COPY_MAGIC = 0x53414c50u; // "SALP"
static constexpr uint32_t FRAMEBUFFER_BYTES = SCREENWIDTH * SCREENHEIGHT * sizeof(uint16_t);
static_assert(FRAMEBUFFER_BYTES >= SAL_STORE_TEMP, "the framebuffer holds the flash store's copy buffer");
static int copiedSet = -1; // the set copied at this boot, to start at once
static bool storeOpen = false;

static int takePendingCopy(int *variant)
{
    if (watchdog_hw->scratch[0] != PENDING_COPY_MAGIC)
        return -1;
    const uint32_t v = watchdog_hw->scratch[1];
    watchdog_hw->scratch[0] = 0;
    const uint32_t set = v & 0xff;
    *variant = (int)((v >> 8) & 0xff);
    return set < SAL_SET_COUNT && *variant < sal_sets[set].nvariants ? (int)set : -1;
}

// Before initAll(): no restart of picoSalamander is a ROM picked in the browser:
// not the one for a copy into flash, nor the one that applies Disable PSRAM
// (pico_shared's writeFlashParamsToFlash()).
static void clearRestartMark()
{
    watchdog_hw->scratch[4] = 0; // the SDK's watchdog_enable() mark
}

static void flashErase(uint32_t offset, uint32_t len)
{
    Frens::flashEraseSafe(offset, len);
}

static void flashProgram(uint32_t offset, const uint8_t *data, uint32_t len)
{
    Frens::flashProgramSafe(offset, data, len);
}

static void flashCopying(int set)
{
    static bool led = false, told = false;
    led = !led;
    Frens::blinkLed(led);
    if (!told)
        printf("Copying %s to flash\n", sal_sets[set].title);
    told = true;
}

static void openFlashStore()
{
    if (Frens::isPsramEnabled() || storeOpen || !ROM_FILE_ADDR || maxRomSize <= 0)
        return;
    // the store starts on a 64 KB block, for the erases
    uintptr_t start = (ROM_FILE_ADDR + 0xffff) & ~(uintptr_t)0xffff;
    uintptr_t end = ROM_FILE_ADDR + (uint32_t)maxRomSize;
    if (end > XIP_BASE + 16 * 1024 * 1024) // the most XIP reaches
        end = XIP_BASE + 16 * 1024 * 1024;
    if (end <= start)
        return;
    sal_flash_t fl;
    fl.base = (const uint8_t *)start;
    fl.offset = (uint32_t)(start - XIP_BASE);
    fl.size = (uint32_t)(end - start) & ~0xffffu;
    fl.erase = flashErase;
    fl.program = flashProgram;
    fl.copying = flashCopying;
    sal_store_open(&fl);
    storeOpen = true;
    printf("Flash store: %lu KB at 0x%08lx, %d slot(s)\n", (unsigned long)(fl.size / 1024), (unsigned long)start,
           sal_store_slots());
}

// initAll()'s pre-video-init task: a set waiting to be copied is copied now.
static void prepareFlash()
{
    openFlashStore();
    int variant = 0;
    const int set = takePendingCopy(&variant);
    if (set < 0 || !storeOpen)
        return;
    char dir[48];
    setDir(set, dir, sizeof(dir));
    const uint64_t t0 = Frens::time_us();
    uint8_t *temp = (uint8_t *)fbLine(0); // the display has not started
    sal_store_copy((sal_set_id_t)set, variant, &romIo, dir, temp, FRAMEBUFFER_BYTES);
    memset(temp, 0, FRAMEBUFFER_BYTES);
    copiedSet = set;
    printf("Copied %s to flash in %lu ms: %s\n", sal_sets[set].title, (unsigned long)((Frens::time_us() - t0) / 1000),
           sal_store_variant((sal_set_id_t)set) == variant ? "ok" : "FAILED");
}

// Restarts the board to copy the set into flash; see above.
static void __attribute__((noreturn)) copyAndRestart(int set, int variant)
{
    drawCopyScreen(set);
    sleep_ms(1500); // long enough to read
    watchdog_hw->scratch[1] = (uint32_t)set | ((uint32_t)variant << 8);
    watchdog_hw->scratch[0] = PENDING_COPY_MAGIC;
    // watchdog_enable(), not watchdog_reboot(0,0,0), for pico-bootLoader
    watchdog_enable(1, false);
    while (true)
        tight_loop_contents();
}

// ---------------------------------------------------------------------------
// The sets that can be played: complete on the card, or in the flash store
// ---------------------------------------------------------------------------
static void probeSets()
{
    char dir[48];
    navailable = 0;
    for (int s = 0; s < SAL_SET_COUNT; s++)
    {
        available[s] = -1;
        probed[s] = 0;
        if (sdOk)
        {
            setDir(s, dir, sizeof(dir));
            probed[s] = sal_probe((sal_set_id_t)s, &romIo, dir);
            available[s] = sal_variant_found((sal_set_id_t)s, probed[s]);
        }
        const int stored = storeOpen ? sal_store_variant((sal_set_id_t)s) : -1;
        if (available[s] < 0 && stored >= 0)
            available[s] = stored; // in flash, the card not needed
        if (available[s] >= 0)
        {
            navailable++;
            printf("%-12s %s (%s)%s\n", sal_sets[s].title, sal_sets[s].variant_set[available[s]],
                   sal_sets[s].variant_name[available[s]], stored >= 0 ? ", in flash" : "");
        }
        else
        {
            printf("%-12s not found (%d files of it)\n", sal_sets[s].title, __builtin_popcountll(probed[s]));
        }
    }
}

// ---------------------------------------------------------------------------
// The DIP switches: rows of the settings menu while a set runs
// (menuSetEmulatorOptions in menu.h), kept in a file per set,
// GAMESAVEDIR/SALAMANDER/<folder>.DIP, with a line per variant,
// "salamandj=ff 42 e0": DSW0, DSW1 and IN0, in hex. A change restarts
// the game, which then sees the switches from its start.
// ---------------------------------------------------------------------------
static void dipPath(char *buf, size_t n, int set)
{
    snprintf(buf, n, SAVEDIR "/%s.DIP", sal_sets[set].folder);
}

static const sal_dip_t *dips = nullptr;
static int ndips = 0;
static uint8_t dipPorts[SAL_DIP_PORTS];
static bool dipsChanged = false;
// The rows a set can have, eight: dipGets/dipSets below. pico_shared's menu takes up to
// MENU_MAX_EMULATOR_OPTIONS; the array is not that long, which would only
// cost SRAM.
#define DIP_ROWS 8
static_assert(DIP_ROWS <= MENU_MAX_EMULATOR_OPTIONS, "the settings menu shows every row");
static MenuEmulatorOption dipOptions[DIP_ROWS];

// What the file holds per variant of the set; have[v]: it holds variant v.
static void readDipFile(int set, uint8_t ports[][SAL_DIP_PORTS], bool *have)
{
    if (!sdOk)
        return;
    char path[48];
    dipPath(path, sizeof(path), set);
    char text[SAL_MAX_VARIANTS * 24];
    UINT n = 0;
    FIL *fil = (FIL *)Frens::f_malloc(sizeof(FIL));
    if (fil && f_open(fil, path, FA_READ) == FR_OK)
    {
        if (f_read(fil, text, sizeof(text) - 1, &n) != FR_OK)
            n = 0;
        f_close(fil);
    }
    Frens::f_free(fil);
    text[n] = 0;
    for (char *line = strtok(text, "\r\n"); line; line = strtok(nullptr, "\r\n"))
    {
        char *p = strchr(line, '=');
        if (!p)
            continue;
        *p++ = 0;
        for (int v = 0; v < sal_sets[set].nvariants; v++)
        {
            if (strcmp(line, sal_sets[set].variant_set[v]))
                continue;
            uint8_t got[SAL_DIP_PORTS];
            int i = 0;
            for (; i < SAL_DIP_PORTS; i++)
            {
                char *end;
                const unsigned long x = strtoul(p, &end, 16);
                if (end == p || x > 0xff)
                    break;
                got[i] = (uint8_t)x;
                p = end;
            }
            if (i == SAL_DIP_PORTS)
            {
                memcpy(ports[v], got, sizeof(got));
                have[v] = true;
            }
        }
    }
}

// The running variant's switches; the lines of the set's other variants stay.
static void saveDips()
{
    if (!sdOk)
        return;
    const sal_set_info_t *si = &sal_sets[running];
    uint8_t ports[SAL_MAX_VARIANTS][SAL_DIP_PORTS];
    bool have[SAL_MAX_VARIANTS] = {};
    readDipFile(running, ports, have);
    memcpy(ports[available[running]], dipPorts, sizeof(dipPorts));
    have[available[running]] = true;

    char path[48];
    dipPath(path, sizeof(path), running);
    f_mkdir(GAMESAVEDIR);
    f_mkdir(SAVEDIR);
    FIL *fil = (FIL *)Frens::f_malloc(sizeof(FIL));
    if (fil && f_open(fil, path, FA_WRITE | FA_CREATE_ALWAYS) == FR_OK)
    {
        for (int v = 0; v < si->nvariants; v++)
        {
            if (!have[v])
                continue;
            char line[32];
            const int n = snprintf(line, sizeof(line), "%s=%02x %02x %02x\n", si->variant_set[v], ports[v][SAL_DIP_DSW0],
                                   ports[v][SAL_DIP_DSW1], ports[v][SAL_DIP_IN0]);
            UINT bw;
            f_write(fil, line, n, &bw);
        }
        f_close(fil);
    }
    Frens::f_free(fil);
}

template <int K>
static int dipGet()
{
    return sal_dip_choice(&dips[K], dipPorts);
}

// Called for every row on SAVE, in order. The file is written at the last row,
// not when the menu returns: saving a change of Disable PSRAM restarts the
// board from within the menu.
template <int K>
static void dipSet(int choice)
{
    const uint8_t was = dipPorts[dips[K].port];
    sal_dip_select(&dips[K], dipPorts, choice);
    if (dipPorts[dips[K].port] != was)
        dipsChanged = true;
    if (K == ndips - 1 && dipsChanged)
        saveDips();
}

static int (*const dipGets[DIP_ROWS])(void) = {
    dipGet<0>, dipGet<1>, dipGet<2>, dipGet<3>, dipGet<4>, dipGet<5>, dipGet<6>, dipGet<7>,
};
static void (*const dipSets[DIP_ROWS])(int) = {
    dipSet<0>, dipSet<1>, dipSet<2>, dipSet<3>, dipSet<4>, dipSet<5>, dipSet<6>, dipSet<7>,
};

// The rows of the variant just started, and the values kept for it. What the
// file holds that is not a choice of a row is left at its default.
static void startDips(int set, int variant)
{
    dips = sal_sets[set].dips[variant];
    ndips = sal_sets[set].ndips[variant];
    dipsChanged = false;

    uint8_t defaults[SAL_DIP_PORTS];
    sal_dip_defaults((sal_set_id_t)set, variant, defaults);
    memcpy(dipPorts, defaults, sizeof(dipPorts));

    uint8_t saved[SAL_MAX_VARIANTS][SAL_DIP_PORTS];
    bool have[SAL_MAX_VARIANTS] = {};
    readDipFile(set, saved, have);
    for (int k = 0; k < ndips; k++)
    {
        const int choice = have[variant] ? sal_dip_choice(&dips[k], saved[variant]) : -1;
        if (choice >= 0)
            sal_dip_select(&dips[k], dipPorts, choice);
        dipOptions[k] = {dips[k].label, dips[k].help, dips[k].count, dips[k].names,
                         sal_dip_choice(&dips[k], defaults), dipGets[k], dipSets[k]};
    }
    menuSetEmulatorOptions(dipOptions, ndips);
    sal_set_dips(dipPorts);
}

// ---------------------------------------------------------------------------
// Starting a set
// ---------------------------------------------------------------------------
static void enterChooser();
static void waitSound();

// The data of the set started last, when built in PSRAM: freed before another
// set is loaded (the machine is not running then).
static const uint8_t *psramParts[SAL_P_COUNT];

static void freePsramParts()
{
    for (int p = 0; p < SAL_P_COUNT; p++)
    {
        if (psramParts[p])
            psramFree((void *)psramParts[p]);
        psramParts[p] = nullptr;
    }
}

static void startSet(int set)
{
    const int v = available[set];
    char dir[48];
    setDir(set, dir, sizeof(dir));
    const uint8_t *parts[SAL_P_COUNT];
    const uint64_t t0 = Frens::time_us();
    const bool psram = Frens::isPsramEnabled();
    waitSound(); // the sound board is not running on core1 while it is set up
    freeCore();
    if (psram)
    {
        freePsramParts();
        Loading progress;
        const sal_io_t io = drawLoadingScreen(set, v, progress);
        const sal_files_t got = sal_load((sal_set_id_t)set, v, &io, dir, psramAlloc, psramFree, parts);
        if (got != sal_variant_files((sal_set_id_t)set, v))
        {
            for (int p = 0; p < SAL_P_COUNT; p++)
                if (parts[p])
                    psramFree((void *)parts[p]);
            drawFailedScreen(set, "Its files could not be read.");
            state = State::Failed;
            return;
        }
        for (int p = 0; p < SAL_P_COUNT; p++)
            psramParts[p] = parts[p];
    }
    else
    {
        // from the flash store, copied there first if it is not, or holds
        // another variant than the card
        if (sal_store_variant((sal_set_id_t)set) != v)
        {
            // Copied at this boot and still not there: copying again would only
            // restart the board over and over, wearing the flash.
            if (set == copiedSet)
            {
                drawFailedScreen(set, "It could not be copied into flash.");
                state = State::Failed;
                return;
            }
            if (sdOk && sal_store_room())
                copyAndRestart(set, v);
            drawFailedScreen(set, "It does not fit in flash.");
            state = State::Failed;
            return;
        }
        if (!sal_store_parts((sal_set_id_t)set, parts))
        {
            drawFailedScreen(set, "Its copy in flash is bad.");
            state = State::Failed;
            return;
        }
    }
    bool started = true;
#if !FRENS_LCD
    // Before sal_start(): the last thing that does is to fill the heap with copies
    // of ROM pages, down to what is kept of it. After that there was no room for
    // this buffer, or there was, depending on a few bytes more or less.
    if (sal_sets[set].vertical)
        started = (turnBuf = (uint16_t *)heapAlloc(TURN_BAND * SAL_W * sizeof(uint16_t))) != nullptr;
#endif
    started = started && sal_start((sal_set_id_t)set, v, parts, coreAlloc);
    if (!started)
    {
        printf("%s: not enough memory, %lu bytes of SRAM free\n", sal_sets[set].title,
               (unsigned long)mallinfo().fordblks);
        freeCore();
        drawFailedScreen(set, "There is not enough memory for it.");
        state = State::Failed;
        return;
    }
    startDips(set, v);
    sal_sound_reset();
    sal_render_begin();
    running = set;
    writeLastSet(set);
    printf("Started %s (%s) from %s in %lu ms; %lu bytes of SRAM, %lu of PSRAM; %lu bytes of SRAM free\n",
           sal_sets[set].title, sal_sets[set].variant_set[v], psram ? "PSRAM" : "flash",
           (unsigned long)((Frens::time_us() - t0) / 1000), (unsigned long)coreSram, (unsigned long)corePsram,
           (unsigned long)mallinfo().fordblks);
    sal_pads_reset(&pads);
    pads.buttons = sal_pads_buttons(set, v);
    state = State::Game;
}

static bool fromSplash = false; // the splash screen is still shown

static void enterChooser()
{
    setTallCanvas(false);
    waitSound();
    freeCore();
    running = -1;
    menuSetEmulatorOptions(nullptr, 0); // the DIP switches are those of a running set
    int sel = readLastSet();
    if (available[sel] < 0)
        for (int s = 0; s < SAL_SET_COUNT; s++)
            if (available[s] >= 0)
                sel = s;
    sal_pads_reset(&pads);
    carouselBegin(carousel, sel);
    if (fromSplash)
        carouselReveal();
    fromSplash = false;
    state = State::Chooser;
}

// Where the board goes after booting, or when a game is quit.
static void enterSets()
{
    if (navailable == 0)
    {
        state = State::NoSets;
        drawNoSetsScreen();
    }
    else if (navailable == 1)
    {
        for (int s = 0; s < SAL_SET_COUNT; s++)
            if (available[s] >= 0)
                startSet(s);
    }
    else
    {
#if FRENS_ATTRACT_APP
        // pico-bootLoader attract mode: a random set, which the carousel
        // runs to before it starts
        if (Frens::attractActive())
        {
            int pick = (int)(get_rand_32() % (uint32_t)navailable);
            for (int s = 0; s < SAL_SET_COUNT; s++)
                if (available[s] >= 0 && pick-- == 0)
                {
                    printf("Attract mode: set %d\n", s);
                    enterChooser();
                    carouselAttract(carousel, s);
                    return;
                }
        }
#endif
        enterChooser();
    }
}

// ---------------------------------------------------------------------------
// Audio: one frame of stereo samples to whichever sink is active.
//
// See pico-galagino's main.cpp (from pico-mooncresta): the I2S ring keeps a
// cushion of AUDIO_CUSHION samples in front of each frame's burst, refilled
// with silence when the sink has drained, and a frame pushes one sample less
// or more when the level drifts; the HSTX data-island queue is clocked with
// the frames and only gets a small cushion when it has run dry. A frame's
// sound is pushed at the start of the next frame, right after the pace. Runs
// from SRAM.
// ---------------------------------------------------------------------------
#define AUDIO_CUSHION 512   // ~12 ms
#define AUDIO_TRIM_BAND 192 // drift tolerated before a frame is trimmed
#define HSTX_CUSHION 32     // ~0.7 ms, 8 packets

// Whether the HDMI queue has run dry, for HSTX_CUSHION. On a board whose sound goes only to
// the PWM output (the PicoPocket handhelds: an SPI LCD without an I2S DAC),
// hstx_di_queue_get_level() is always 0, and a cushion in every frame would leave a gap of
// silence in the sound each frame; there the PWM ring's own level stands in for it.
static inline bool hdmiQueueEmpty()
{
#if FRENS_LCD && !EXT_AUDIO_IS_ENABLED && PWM_AUDIO_IS_ENABLED
    return pwm_audio_queued_frames() == 0;
#else
    return hstx_di_queue_get_level() == 0;
#endif
}

static inline int16_t applyGain(int x, int gainQ8)
{
    int32_t v = (x * gainQ8) >> 8;
    if (v > 32767)
        v = 32767;
    else if (v < -32768)
        v = -32768;
    return (int16_t)v;
}

static inline int ringQueued()
{
#if EXT_AUDIO_IS_ENABLED
    return I2S_AUDIO_RING_SIZE - 1 - EXT_AUDIO_GET_FREE();
#else
    return 0;
#endif
}

static inline void ringPut(int16_t l, int16_t r)
{
#if EXT_AUDIO_IS_ENABLED
    EXT_AUDIO_ENQUEUE_SAMPLE(l, r);
#else
    (void)l;
    (void)r;
#endif
}

#if SAL_FRAME_STATS
static uint64_t audioSq; // the pushed samples' energy, for the loudness in the stats
static uint32_t audioN;
#endif

static void __noinline __not_in_flash_func(pushAudio)(const int16_t *buf, int n)
{
    const bool mute = !settings.flags.audioEnabled;
#if SAL_FRAME_STATS
    for (int i = 0; i < 2 * n; i++)
        audioSq += (uint32_t)(buf[i] * buf[i]);
    audioN += (uint32_t)(2 * n);
#endif

#if EXT_AUDIO_IS_ENABLED
    const bool ext = settings.flags.useExtAudio || Frens::isHeadPhoneJackConnected();
#else
    const bool ext = false;
#endif

    if (!ext)
    {
        if (hdmiQueueEmpty())
        {
            for (int i = 0; i < HSTX_CUSHION; i++)
                hstx_push_audio_sample(0, 0);
        }
        for (int i = 0; i < n; i++)
        {
            const int16_t l = mute ? 0 : buf[2 * i], r = mute ? 0 : buf[2 * i + 1];
#if ENABLE_VU_METER
            if (settings.flags.enableVUMeter)
                addSampleToVUMeter((int16_t)((l + r) / 2));
#endif
            hstx_push_audio_sample(applyGain(l, DVI_AUDIO_GAIN_Q8), applyGain(r, DVI_AUDIO_GAIN_Q8));
        }
        return;
    }

    // the cushion and the drift trim, see above
    const int queued = ringQueued();
    int repeat = 0;
    if (queued < AUDIO_CUSHION / 4)
    {
        for (int i = queued; i < AUDIO_CUSHION; i++)
            ringPut(0, 0);
    }
    else if (queued > AUDIO_CUSHION + AUDIO_TRIM_BAND)
    {
        n--;
    }
    else if (queued < AUDIO_CUSHION - AUDIO_TRIM_BAND)
    {
        repeat = 1;
    }

    int16_t l = 0, r = 0;
    for (int i = 0; i < n; i++)
    {
        l = mute ? 0 : buf[2 * i];
        r = mute ? 0 : buf[2 * i + 1];
#if ENABLE_VU_METER
        if (settings.flags.enableVUMeter)
            addSampleToVUMeter((int16_t)((l + r) / 2));
#endif
        ringPut(applyGain(l, EXT_AUDIO_GAIN_Q8), applyGain(r, EXT_AUDIO_GAIN_Q8));
    }
    if (repeat)
        ringPut(applyGain(l, EXT_AUDIO_GAIN_Q8), applyGain(r, EXT_AUDIO_GAIN_Q8));
}

// ---------------------------------------------------------------------------
// The sound board on core1, see "The sound board on core1" above.
//
// Frames are handed over through SOUND_SLOTS slots, frame i in slot i mod
// SOUND_SLOTS, with three counters: core0 copies a frame's events into its
// slot and raises `posted`; core1 makes the sound of each frame posted and
// raises `done`; core0 pushes the sound of the frames done and raises
// `pushed`. core0 posts frame k at the end of its own work on it (about 10 ms
// into the frame) and pushes frame k-1 at the start of frame k+2: core1 has
// nearly two frames for each frame, while it also serves the display's
// interrupts, so core0 never has to wait for it. A slot is only written by
// core1 between its post and its sound being done, and by core0 otherwise.
// ---------------------------------------------------------------------------
#define SOUND_SLOTS 3
static bool soundOnCore1 = false;
typedef struct
{
    int16_t audio[2 * SAMPLES_PER_FRAME]; // stereo, interleaved
    int nevents;
    sal_event_t events[SAL_MAX_EVENTS];
} SoundSlot;
// The first in SCRATCH_X, which core1's stack leaves unused (CMakeLists.txt),
// the others on the heap: nullptr when there is no sound.
static SoundSlot __scratch_x("sound") soundSlot0;
static SoundSlot *soundSlots[SOUND_SLOTS];
static volatile uint32_t soundPosted = 0, soundDone = 0;
static uint32_t soundPushed = 0; // core0's own

// The settings menu can have the slots on the heap, 7 KB: on a board without
// PSRAM the running set may have taken nearly all there is. Only while core1 is
// idle (waitSound()).
static void freeSoundSlots()
{
    for (int i = SOUND_SLOTS - 1; i > 0; i--)
        free(soundSlots[i]);
    memset(soundSlots, 0, sizeof(soundSlots));
}

static void takeSoundSlots()
{
    for (int i = 1; i < SOUND_SLOTS; i++)
        soundSlots[i] = (SoundSlot *)__real_malloc(sizeof(SoundSlot));
    if (soundSlots[1] && soundSlots[2])
    {
        soundSlots[0] = &soundSlot0;
        return;
    }
    freeSoundSlots();
    printf("No memory for the sound\n");
}

#if SAL_FRAME_STATS
static void statsStartCounter();
#endif

static void __not_in_flash_func(soundTask)()
{
#if SAL_FRAME_STATS
    static bool counting = false; // the cycle counter is per core
    if (!counting)
    {
        statsStartCounter();
        counting = true;
    }
#endif
    const uint32_t done = soundDone;
    if (done == soundPosted)
        return;
    __dmb();
    const int slot = done % SOUND_SLOTS;
    sal_sound_frame(soundSlots[slot]->events, soundSlots[slot]->nevents, soundSlots[slot]->audio, SAMPLES_PER_FRAME);
    __dmb();
    soundDone = done + 1;
}

// Waits until core1 has made the sound of frames up to `frames`. A core1 that
// does not answer (it should within a frame) makes the sound go back to core0.
static void __not_in_flash_func(waitSoundDone)(uint32_t frames)
{
    const uint64_t t0 = Frens::time_us();
    while ((int32_t)(soundDone - frames) < 0)
    {
        if (Frens::time_us() - t0 > 100000)
        {
            printf("Sound on core1 does not answer: on core0 from now on\n");
            video_output_set_background_task(nullptr);
            soundOnCore1 = false;
            soundDone = soundPosted;
            break;
        }
        tight_loop_contents();
    }
    __dmb();
}

// core1 idle, nothing pending: before the sound board is reset or set up,
// and around the settings menu. The sound not pushed yet is dropped.
static void waitSound()
{
    if (!soundOnCore1)
        return;
    waitSoundDone(soundPosted);
    soundPushed = soundPosted;
}

static void __not_in_flash_func(postSound)(const sal_event_t *events, int n)
{
    if (soundPosted - soundPushed >= SOUND_SLOTS)
    {
        // the slot is still taken (not pushed yet): drop that frame's sound
        waitSoundDone(soundPushed + 1);
        soundPushed++;
    }
    SoundSlot &slot = *soundSlots[soundPosted % SOUND_SLOTS];
    for (int i = 0; i < n; i++)
        slot.events[i] = events[i];
    slot.nevents = n;
    __dmb();
    soundPosted = soundPosted + 1;
}

// The sound to push at the start of a frame: two frames before the one posted
// last, or nothing when there is none yet.
static const int16_t *__not_in_flash_func(core1SoundToPush)()
{
    if (soundPosted - soundPushed < SOUND_SLOTS)
        return nullptr;
    waitSoundDone(soundPushed + 1);
    if (!soundOnCore1)
        return nullptr;
    const int16_t *audio = soundSlots[soundPushed % SOUND_SLOTS]->audio;
    soundPushed++;
    return audio;
}

// The sound of the frame just run: made here, or handed to core1.
static void __not_in_flash_func(makeSound)()
{
    const sal_event_t *events;
    const int n = sal_take_events(&events);
    if (!soundSlots[0])
        return;
    if (soundOnCore1)
    {
        postSound(events, n);
        return;
    }
    sal_sound_frame(events, n, soundSlots[0]->audio, SAMPLES_PER_FRAME);
    audioPending = true;
}

// At the start of a frame: the sound of an earlier frame to the audio sinks.
static void __not_in_flash_func(pushFrameSound)()
{
    if (soundOnCore1)
    {
        const int16_t *audio = core1SoundToPush();
        if (audio)
            pushAudio(audio, SAMPLES_PER_FRAME);
        return;
    }
    if (audioPending)
    {
        pushAudio(soundSlots[0]->audio, SAMPLES_PER_FRAME);
        audioPending = false;
    }
}

// ---------------------------------------------------------------------------
// Video: draw the picture from the machine's RAM as it is, plus the FPS
// digits. Called right after the frame pace returns, i.e. at the start of
// output VBLANK, before the next frame of the main CPU runs, so the
// single-buffered framebuffer is rewritten ahead of scan-out, band by band.
// The sprites and colours were prepared (sal_render_begin) at the end of the
// frame before, and an earlier frame's sound is pushed after the first band:
// nothing comes between the pace and the first rows, which the display
// reaches 1.6 ms after the pace. The borders are painted only when they need
// it.
// ---------------------------------------------------------------------------
static bool bordersValid = false;
static bool fpsShown = false;
static bool skipDraw = false; // the last frame ran late: this one is not drawn

#if SAL_FRAME_STATS
#include "hardware/structs/m33.h"
#include "hardware/clocks.h"

// sal_internal.h's profiling: cycles per part of a frame, from the DWT cycle
// counter
extern "C" uint32_t sal_prof[8];
extern "C" uint32_t __not_in_flash_func(sal_cycles)(void)
{
    return m33_hw->dwt_cyccnt;
}

static void statsStartCounter()
{
    m33_hw->demcr |= M33_DEMCR_TRCENA_BITS;
    m33_hw->dwt_ctrl |= M33_DWT_CTRL_CYCCNTENA_BITS;
}

static struct
{
    uint32_t frames, emu_sum, emu_max, draw_sum, draw_max;
    uint32_t idle_sum, idle_min, late, skipped; // paceFrame(): the wait for the display
} stats = {0, 0, 0, 0, 0, 0, UINT32_MAX, 0, 0};

static void statsAdd(uint32_t emu, uint32_t draw)
{
    stats.emu_sum += emu;
    stats.draw_sum += draw;
    if (emu > stats.emu_max)
        stats.emu_max = emu;
    if (draw > stats.draw_max)
        stats.draw_max = draw;
    if (++stats.frames == 300)
    {
        printf("frame stats: emulate %lu us (max %lu), draw %lu us (max %lu), %lu fps\n",
               (unsigned long)(stats.emu_sum / stats.frames), (unsigned long)stats.emu_max,
               (unsigned long)(stats.draw_sum / stats.frames), (unsigned long)stats.draw_max, (unsigned long)fps);
        const uint32_t mhz = clock_get_hz(clk_sys) / 1000000;
        printf("  idle us: avg %lu min %lu, late frames %lu, frames not drawn %lu\n",
               (unsigned long)(stats.idle_sum / stats.frames), (unsigned long)stats.idle_min,
               (unsigned long)stats.late, (unsigned long)stats.skipped);
        printf("  parts us: main %lu, sound board %lu (YM2151 %lu, PCM+speech %lu), draw %lu (chars %lu, sprites %lu)\n",
               (unsigned long)(sal_prof[0] / mhz / stats.frames), (unsigned long)(sal_prof[1] / mhz / stats.frames),
               (unsigned long)(sal_prof[2] / mhz / stats.frames), (unsigned long)(sal_prof[3] / mhz / stats.frames),
               (unsigned long)(sal_prof[4] / mhz / stats.frames), (unsigned long)(sal_prof[5] / mhz / stats.frames),
               (unsigned long)(sal_prof[6] / mhz / stats.frames));
        memset(sal_prof, 0, sizeof(uint32_t) * 8);
        const sal_stats_t *st = sal_stats();
        printf("  machine: pc %06lx/%04lx, sprites %lu, sound idle cycles %lu, audio rms %lu\n",
               (unsigned long)st->main_pc, (unsigned long)st->sound_pc, (unsigned long)st->sprites_drawn,
               (unsigned long)st->sound_idle_cycles, (unsigned long)(audioN ? (uint32_t)__builtin_sqrt((double)audioSq / audioN) : 0));
        audioSq = 0;
        audioN = 0;
        memset(&stats, 0, sizeof(stats));
        stats.idle_min = UINT32_MAX;
    }
}
#endif

static uint32_t lastDrawUs = 0;

static void paintBorders(int w, int h)
{
    const uint16_t black = rgb(0, 0, 0);
    const int left = (fbWidth - w) / 2, top = (fbHeight - h) / 2;
    for (int y = 0; y < fbHeight; y++)
    {
        uint16_t *dst = fbLine(y);
        if (y < top || y >= top + h)
        {
            for (int x = 0; x < fbWidth; x++)
                dst[x] = black;
            continue;
        }
        for (int x = 0; x < left; x++)
            dst[x] = black;
        for (int x = left + w; x < fbWidth; x++)
            dst[x] = black;
    }
}

// The picture of a game made for a monitor on its side, a few of its rows at a
// time. On the tall canvas (Tate mode off) it is turned upright: its row y is
// the canvas's column 223 - y, its column x the row x. A column takes the whole
// height of the screen, so unlike a band of rows it cannot stay ahead of the
// display. On the normal canvas (Tate mode Bottom right) it is turned by 180
// degrees, from its last row to its first, which stays ahead.
static void __not_in_flash_func(presentTurned)()
{
    const bool upright = fbWidth == TALL_W;
    for (int n = 0; n < SAL_H; n += TURN_BAND)
    {
        const int y = upright ? n : SAL_H - TURN_BAND - n;
        sal_render_rows(turnBuf, SAL_W, y, y + TURN_BAND);
        if (upright)
        {
            uint16_t *dst = fbLine(0) + (TALL_W - SAL_H) / 2 + SAL_H - 1 - y;
            for (int x = 0; x < SAL_W; x++, dst += TALL_W)
                for (int i = 0; i < TURN_BAND; i++)
                    dst[-i] = turnBuf[i * SAL_W + x];
        }
        else
            for (int i = 0; i < TURN_BAND; i++)
            {
                const uint16_t *src = turnBuf + i * SAL_W;
                uint16_t *dst = fbLine(PIC_Y + SAL_H - 1 - (y + i)) + PIC_X + SAL_W;
                for (int x = 0; x < SAL_W; x++)
                    *--dst = *src++;
            }
        if (n + TURN_BAND == DRAW_BAND)
            pushFrameSound();
    }
}

static void __noinline __not_in_flash_func(presentFrame)()
{
    if (state != State::Game)
    {
        pushFrameSound(); // the silence of the menus
        return;
    }
    const uint64_t t0 = Frens::time_us();
    const bool showFps = settings.flags.displayFrameRate;

    // A game made for a monitor on its side: 0 upright; 1, for a monitor turned
    // clockwise, the picture as the machine makes it (TwinBee is MAME's ROT90;
    // pico-1943's game is ROT270, and its 1 and 2 are the other way round);
    // 2 the same turned 180 degrees, for a monitor turned the other way.
    const int tate = sal_vertical() ? settings.flags.tateMode : 1;
    if (setTallCanvas(tate == 0))
        bordersValid = false;
    if (!bordersValid || (fpsShown && !showFps))
    {
        if (tate == 0)
            paintBorders(SAL_H, SAL_W);
        else
            paintBorders(SAL_W, SAL_H);
        bordersValid = true;
        skipDraw = false;
    }
    fpsShown = showFps;

    if (!skipDraw)
    {
        // In bands of rows, each complete (characters and sprites) before the
        // display, which started scanning the picture at the pace, reaches
        // it: a band is drawn in a third of the time its rows take to show.
        if (tate != 1)
            presentTurned();
        for (int y = tate != 1 ? SAL_H : 0; y < SAL_H; y += DRAW_BAND)
        {
#if FRENS_LCD
            sal_render_rows(bandBuf, SAL_W, y, y + DRAW_BAND);
            for (int i = 0; i < DRAW_BAND; i++)
                memcpy(fbLine(PIC_Y + y + i) + PIC_X, bandBuf + i * SAL_W, SAL_W * sizeof(uint16_t));
#else
            sal_render_rows(fbLine(PIC_Y + y) + PIC_X, SCREENWIDTH, y, y + DRAW_BAND);
#endif
            if (y == 0)
                pushFrameSound();
        }
    }
    else
    {
        pushFrameSound();
#if SAL_FRAME_STATS
        stats.skipped++;
#endif
    }

    if (showFps)
    {
        char s[3] = {(char)('0' + (fps / 10) % 10), (char)('0' + fps % 10), 0};
        // in the left border: 32 pixels wide, 16 on the tall canvas
        overlayText(tate == 0 ? 0 : 1, 1, s, rgb(255, 255, 255), rgb(0, 0, 0));

        // Below it, "R" and the HSTX auto-resyncs since boot, so a display
        // glitch shows, as in the other emulators. It must stay in the border:
        // text over the picture is drawn after the beam has passed and is
        // overwritten by the next frame's band before it shows. The border is
        // four cells wide, so the count moves to column 0 at 100 and stops at
        // 999; the serial log gives the exact total with each resync. The tall
        // canvas has no room for it.
#if FRENS_HDMI // the LCD (FRENS_LCD) has no resyncs
        if (tate == 0)
        {
            lastDrawUs = (uint32_t)(Frens::time_us() - t0);
            return;
        }
        int n = get_video_output_resync_count();
        if (n > 999)
            n = 999;
        char r[5];
        int len = 0;
        r[len++] = 'R';
        if (n >= 100)
            r[len++] = (char)('0' + n / 100);
        if (n >= 10)
            r[len++] = (char)('0' + (n / 10) % 10);
        r[len++] = (char)('0' + n % 10);
        r[len] = 0;
        overlayText(len > 3 ? 0 : 1, 2, r, rgb(255, 255, 255), rgb(0, 0, 0));
#endif
    }
    lastDrawUs = (uint32_t)(Frens::time_us() - t0);
}

// ---------------------------------------------------------------------------
// Input
// ---------------------------------------------------------------------------

// One GPIO port's pad in io::GamePadState button bits; see pico-outrun's
// nespadGameBits() for why the pad type is read as "SNES or not".
static uint32_t nespadGameBits(uint16_t n, uint8_t type)
{
    typedef io::GamePadState::Button B;
    uint32_t b = 0;
    if (n & (1u << 2)) b |= B::SELECT;
    if (n & (1u << 3)) b |= B::START;
    if (n & (1u << 4)) b |= B::UP;
    if (n & (1u << 5)) b |= B::DOWN;
    if (n & (1u << 6)) b |= B::LEFT;
    if (n & (1u << 7)) b |= B::RIGHT;
    if (type != NESPAD_TYPE_SNES)
    {
        if (n & (1u << 0)) b |= B::A;
        if (n & (1u << 1)) b |= B::B;
    }
    else
    {
        if (n & (1u << 0)) b |= B::B;
        if (n & (1u << 1)) b |= B::Y;
        if (n & (1u << 8)) b |= B::A;
        if (n & (1u << 9)) b |= B::X;
    }
    return b;
}

// io::GamePadState buttons to sal_input.h's pad bits.
static uint32_t padBits(uint32_t b)
{
    typedef io::GamePadState::Button B;
    uint32_t p = 0;
    if (b & B::A) p |= SAL_PAD_A;
    if (b & B::B) p |= SAL_PAD_B;
    if (b & B::X) p |= SAL_PAD_X;
    if (b & B::Y) p |= SAL_PAD_Y;
    if (b & B::SELECT) p |= SAL_PAD_SELECT;
    if (b & B::START) p |= SAL_PAD_START;
    if (b & B::UP) p |= SAL_PAD_UP;
    if (b & B::DOWN) p |= SAL_PAD_DOWN;
    if (b & B::LEFT) p |= SAL_PAD_LEFT;
    if (b & B::RIGHT) p |= SAL_PAD_RIGHT;
    return p;
}

// The two players' controllers: *p1 and *p2 the pads' own buttons (coin,
// start, the menu), *g1 and *g2 by role, which the game plays (sal_pads_roles():
// the Button Layout setting applies to the pads with four face buttons).
// Player 1: the first USB pad, the first GPIO pad and the Wii pad; player 2:
// the second USB pad and the second GPIO pad.
static void readPads(uint16_t wii, uint32_t *p1, uint32_t *p2, uint32_t *g1, uint32_t *g2)
{
    typedef io::GamePadState::Button B;
    const int snesLayout = settings.flags.snesButtonLayout;
    uint32_t a = 0, b = 0, ga = 0, gb = 0;
    // One pad: its buttons, and the same by role.
    auto add = [snesLayout](uint32_t &p, uint32_t &g, uint32_t buttons, bool fourFaceButtons) {
        const uint32_t bits = padBits(buttons);
        p |= bits;
        g |= sal_pads_roles(bits, snesLayout && fourFaceButtons);
    };
    auto &gp = io::getCurrentGamePadState(0);
    if (gp.connected)
        add(a, ga, gp.buttons, gp.snesFaceButtons);
    auto &gp2 = io::getCurrentGamePadState(1);
    if (gp2.connected)
        add(b, gb, gp2.buttons, gp2.snesFaceButtons);
#if NES_PIN_CLK != -1
    add(a, ga, nespadGameBits(nespad_states_ext[0], nespad_padtype[0]), nespad_padtype[0] == NESPAD_TYPE_SNES);
#endif
#if NES_PIN_CLK_1 != -1
    add(b, gb, nespadGameBits(nespad_states_ext[1], nespad_padtype[1]), nespad_padtype[1] == NESPAD_TYPE_SNES);
#endif
    // The handheld's own buttons (HW_CONFIG 20, FRENS_GPIO_GAMEPAD): player 1, with two face
    // buttons, as a NES pad. 0 on a board without them.
    add(a, ga, io::readGpioGamePad(), false);
    uint32_t w = 0;
    if (wii & (1u << 0)) w |= B::A;
    if (wii & (1u << 1)) w |= B::B;
    if (wii & (1u << 2)) w |= B::SELECT;
    if (wii & (1u << 3)) w |= B::START;
    if (wii & (1u << 4)) w |= B::UP;
    if (wii & (1u << 5)) w |= B::DOWN;
    if (wii & (1u << 6)) w |= B::LEFT;
    if (wii & (1u << 7)) w |= B::RIGHT;
    if (wii & (1u << 8)) w |= B::X;
    if (wii & (1u << 9)) w |= B::Y;
    add(a, ga, w, true); // the Wii Classic controller has four, as pico-infonesPlus takes it
    *p1 = a;
    *p2 = b;
    *g1 = ga;
    *g2 = gb;
}

// ---------------------------------------------------------------------------
// Wii Classic controller (I2C): started here before the game and retried
// about once a second while no pad answers. From pico-mooncresta.
// ---------------------------------------------------------------------------
#if WII_PIN_SDA >= 0 and WII_PIN_SCL >= 0
static void wiipadPoll()
{
    static int frames = 0;
    if (wiipad_is_connected() || ++frames < 60)
        return;
    frames = 0;
    wiipad_begin();
}
#endif

// ---------------------------------------------------------------------------
// Frame pacing: one game frame per displayed frame, from the display's frame
// counter (see pico-galagino's main.cpp). A frame that overruns a displayed
// frame is caught up by starting the next one at once, so no sound is lost,
// and the next picture is not drawn, which gives the time back; one more than
// a frame behind, the missed frames are dropped.
// ---------------------------------------------------------------------------
static inline uint32_t displayFrameCounter()
{
    return hstx_getframecounter();
}

static void paceFrame(bool init)
{
    static uint32_t target = 0;
    if (init)
    {
        target = displayFrameCounter();
        skipDraw = false;
        return;
    }
    target++;
    const int32_t lag = (int32_t)(displayFrameCounter() - target);
#if SAL_FRAME_STATS
    const uint64_t w0 = Frens::time_us();
#endif
    skipDraw = false;
    if (lag < 0)
    {
        while ((int32_t)(displayFrameCounter() - target) < 0)
            __compiler_memory_barrier(); // the counter is advanced by core1
    }
    else if (lag > 0)
    {
        target = displayFrameCounter();
        skipDraw = true;
#if SAL_FRAME_STATS
        stats.late++;
#endif
    }
#if SAL_FRAME_STATS
    const uint32_t idle = (uint32_t)(Frens::time_us() - w0);
    stats.idle_sum += idle;
    if (idle < stats.idle_min)
        stats.idle_min = idle;
#endif
}

// ---------------------------------------------------------------------------
// Once per frame
// ---------------------------------------------------------------------------
static void processPerFrame()
{
    paceFrame(false);

    presentFrame(); // and, after its first band, the sound of an earlier frame
    if (state == State::Chooser)
        carouselRender(carousel); // ahead of the scan-out

    Frens::pollHeadPhoneJack();

#if ENABLE_VU_METER
    // Fruit Jam Button 2 toggles the VU meter, as in the sibling emulators.
    if (isVUMeterToggleButtonPressed())
    {
        settings.flags.enableVUMeter = !settings.flags.enableVUMeter;
        FrensSettings::savesettings();
        turnOffAllLeds();
    }
#endif

    nespad_read_start();
    Frens::blinkLed((displayFrameCounter() >> 5) & 1);
    nespad_read_finish();

    tuh_task();
    uint16_t wii = 0;
#if WII_PIN_SDA >= 0 and WII_PIN_SCL >= 0
    wiipadPoll();
    wii = wiipad_read(); // boards without the Wii port do not link wiipad at all
#endif

    uint32_t p1 = 0, p2 = 0, g1 = 0, g2 = 0;
    readPads(wii, &p1, &p2, &g1, &g2);
    int settingsCombo = 0, fpsToggle = 0;
    const uint32_t in = sal_pads_map(&pads, p1, p2, g1, g2, settings.flags.rapidFireOnB, &settingsCombo, &fpsToggle);
    if (fpsToggle)
        settings.flags.displayFrameRate = !settings.flags.displayFrameRate;
    // Outside a game SELECT pressed and let go alone, a coin in a game, opens
    // the settings menu too: as in the other emulators' lists
    if (settingsCombo || (state != State::Game && (in & (SAL_IN_COIN1 | SAL_IN_COIN2))))
        showSettings = true;

    if (showSettings)
    {
        showSettings = false;
        waitSound(); // core1 idle: Reset Game resets the sound board from here
        audioPending = false;
        g_settings_visibility = state != State::Game ? visibilityList
                                : navailable > 1     ? visibilityQuit[sal_vertical()]
                                                     : visibilityOnly[sal_vertical()];
        menuCanvas();
        freeSoundSlots(); // the menu may need the memory
        int rval = showSettingsMenu(true);

        // menu.cpp saves only down the SAVE path; `settings` only ever holds
        // committed values, so writing again can never persist a cancelled edit.
        FrensSettings::savesettings();
        scaleMode8_7_ = Frens::applyScreenMode(settings.screenMode);
        Frens::setVolume(settings.volumeLevel);
        takeSoundSlots();

        // Without a set there is nothing to return to. Reboot, so a set just
        // copied onto the card in USB drive mode is picked up.
        if (state == State::NoSets)
        {
            printf("Rebooting to look for the ROM sets again...\n");
            watchdog_reboot(0, 0, 0);
            while (true)
                tight_loop_contents();
        }
        if (state == State::Game)
        {
            const bool newDips = dipsChanged;
            dipsChanged = false;
            if (newDips)
                sal_set_dips(dipPorts);
            if (rval == 3 && navailable > 1) // Quit game: back to the set menu
                enterChooser();
            else if (rval == 5 || newDips) // Reset Game, or the DIP switches changed
            {
                sal_reset();
                sal_sound_reset();
                sal_render_begin();
            }
        }
        else if (state == State::Chooser)
        {
            carouselRedraw();
        }
        else if (state == State::Failed)
        {
            enterSets();
        }
        sal_pads_reset(&pads);
        bordersValid = false; // the menu drew over the whole screen
        paceFrame(true);
        lastFrameUs = Frens::time_us();
        return;
    }

    switch (state)
    {
    case State::Game:
    {
        const uint64_t t0 = Frens::time_us();
        sal_run_frame(in);
        makeSound();
        sal_render_begin(); // the next draw's sprites and colours, from this frame
#if SAL_FRAME_STATS
        statsAdd((uint32_t)(Frens::time_us() - t0), lastDrawUs);
#else
        (void)t0;
#endif
        break;
    }
    case State::Chooser:
    {
        // silence, core1 making nothing
        if (!soundOnCore1 && soundSlots[0])
        {
            memset(soundSlots[0]->audio, 0, sizeof(soundSlots[0]->audio));
            audioPending = true;
        }
        const int set = carouselFrame(carousel, carouselButtons(p1));
        if (set >= 0)
        {
            startSet(set);
            bordersValid = false;
            paceFrame(true);
        }
        break;
    }
    case State::Failed:
#if FRENS_ATTRACT_APP
        // Attract mode: the reason on screen for a few seconds, then the
        // loader's next application
        {
            static int attractFailedFrames = 0;
            if (Frens::attractActive() && ++attractFailedFrames >= 5 * 60)
                Frens::attractNext();
        }
#endif
        if (p1 & SAL_PAD_START)
        {
            enterSets();
            bordersValid = false;
        }
        else
            ArcadeUi::settingsLine();
        break;
    case State::NoSets:
#if FRENS_ATTRACT_APP
        if (Frens::attractActive())
            Frens::attractNext(); // nothing to show
#endif
        ArcadeUi::settingsLine(NO_SETS_MORE);
        break;
    }

    if (settings.flags.displayFrameRate)
    {
        uint64_t now = Frens::time_us();
        uint64_t dt = now - lastFrameUs;
        lastFrameUs = now;
        if (dt > 0)
            fps = (uint32_t)((1000000 + dt / 2) / dt);
    }
}

int main()
{
    // The clock is fixed (see SAL_CLOCKFREQ_KHZ): with the two limits equal
    // there is nothing to choose; initAll() reconciles the setting with
    // FlashParams.
    Frens::setOverclockLimits(SAL_CLOCKFREQ_KHZ, SAL_CLOCKFREQ_KHZ, SAL_VOLTAGE, SAL_VOLTAGE);
    Frens::setClocksAndStartStdio(SAL_CLOCKFREQ_KHZ, SAL_VOLTAGE);

    printf("==========================================================================================\n");
    printf("picoSalamander %s\n", SWVERSION);
    printf("Build date: %s %s\n", __DATE__, __TIME__);
    printf("HW_CONFIG=%d  HSTX=%d  CPU freq: %lu kHz\n", HW_CONFIG, HSTX, (unsigned long)(clock_get_hz(clk_sys) / 1000));
    printf("==========================================================================================\n");

#if SAL_FRAME_STATS
    statsStartCounter();
#endif
    FrensSettings::initSettings(FrensSettings::ARCADE);
    sal_init(SAL_FMT_RGB555, SAMPLERATE);

    // No ROM is ever selected through the browser; the sets are read below.
    // A set waiting to be copied into flash is copied inside initAll(), before
    // the display starts (see "The flash store").
    char dummyRom[FF_MAX_LFN];
    dummyRom[0] = 0;
    clearRestartMark();
    Frens::setPreVideoInitTask(prepareFlash);
    sdOk = Frens::initAll(dummyRom, SAL_CLOCKFREQ_KHZ, 0, 0, AUDIOBUFFERSIZE, false, true);
    Frens::setPreVideoInitTask(nullptr);
    int unused;
    takePendingCopy(&unused); // without a card it was not taken: forget it

    if (sdOk)
    {
        // loadsettings() inside initAll resets every setting when
        // settings.currentDir does not exist. There is no ROM browser to
        // create it, so make it (FR_EXIST later on is fine) and load again.
        f_mkdir("/roms");
        f_mkdir(ROMROOT);
        for (int s = 0; s < SAL_SET_COUNT; s++)
        {
            char dir[48];
            setDir(s, dir, sizeof(dir));
            f_mkdir(dir);
        }
        FrensSettings::loadsettings();
    }
    // All arcade games share /settings_ARC.dat and with it currentDir. Keep it
    // at /roms/arcade, which every arcade game creates.
    strcpy(settings.currentDir, ROMROOT);
    g_settings_visibility = visibilityList;
    g_available_screen_modes = g_available_screen_modes_sal;
    if (!g_available_screen_modes[static_cast<int>(settings.screenMode)])
        settings.screenMode = ScreenMode::NOSCANLINE_1_1;
    scaleMode8_7_ = Frens::applyScreenMode(settings.screenMode);
    // The saved volume, on the DAC or the PWM output (initAll() sets it as well).
    Frens::setVolume(settings.volumeLevel);

#if WII_PIN_SDA >= 0 and WII_PIN_SCL >= 0
    // after initAll(), so after the DAC: see wiipadPoll()
    if (!wiipad_is_connected())
        wiipad_begin();
#endif

    video_output_set_background_task(soundTask);
    soundOnCore1 = true;
    takeSoundSlots();
    printf("Sound board on core1\n");

    openFlashStore(); // without a card initAll() did not; the sets in it still play
    if (copiedSet < 0)
        fromSplash = ArcadeUi::splash(); // it stays while the sets are looked for
    probeSets();
    if (copiedSet >= 0 && available[copiedSet] >= 0)
        startSet(copiedSet); // just copied into flash: started straight away
    else
        enterSets();

    paceFrame(true);
    lastFrameUs = Frens::time_us();
    while (true)
        processPerFrame();
}
