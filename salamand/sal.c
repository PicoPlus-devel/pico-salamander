/*
 * Salamander: the main CPU's side of the board, after MAME's
 * konami/nemesis.cpp (license BSD-3-Clause, copyright-holders Bryan McPhail).
 *
 * Main CPU (68000, 9.216 MHz):
 *   000000-07ffff  ROM
 *   080000-087fff  work RAM
 *   090000-091fff  palette: 2048 colours of xBGR555, a byte on the low half
 *                  of each word
 *   0a0000  (w)    out latch, the high byte: b1-2 coin lockouts, b3 the sound
 *                  CPU's interrupt (on its rising edge)
 *   0a0001  (w)    interrupt latch, the low byte: b0 IRQ1 enable (clearing
 *                  it drops a pending IRQ1), b1 IRQ2 enable (not wired), b2-3
 *                  flip screen
 *   0c0001  (w)    sound latch
 *   0c0002  (r)    DSW0 (coinage)
 *   0c0004  (w)    watchdog
 *   0c2000  (r)    IN0: b0-1 coins, b2 service, b3-4 starts, b5-7 DIPs
 *   0c2002  (r)    IN1: player 1, b7 cabinet
 *   0c2004  (r)    IN2: player 2
 *   0c2006  (r)    DSW1
 *   100000-103fff  video RAM: the tile codes of layer 1, then 0; the colours
 *                  of layer 1, then 0 (64x32 words each)
 *   120000-12ffff  character RAM: 4-bit pixels
 *   180000-180fff  sprites: 256 of 8 words
 *   190000-191fff  scroll RAM: X per raster line of layer 1 (256 words, then
 *                  256 words with bit 8), then layer 0; at 0f00 Y per column
 *                  of layer 0 (64 words), at 0f80 layer 1
 * Inputs are active high. IRQ1 is asserted at the start of vblank (line 240
 * of 264) when enabled, and stays asserted until the game clears the enable.
 *
 * The other boards (sal_start's page tables; the slow side below):
 *
 * GX604 (Black Panther): 080000 the palette, 090000 work RAM, 100000 the
 * colours of layer 0, 1, then the tile codes of layer 0, 1 (also at 104000),
 * 180000 scroll RAM, 190000 sprites; the rest as Salamander's, with the
 * interrupt on level 2.
 *
 * GX456 (Nemesis): 000000-03ffff ROM, 040000 character RAM, 060000-067fff
 * work RAM. GX400 (Gradius, TwinBee, Galactic Warriors): 000000-00ffff ROM,
 * 010000-01ffff program RAM, 020000-027fff the sound CPU's RAM on the low
 * bytes, 030000 character RAM, 070000-073fff work RAM (Gradius only),
 * 080000-0bffff data ROM, kept here at 40000 of the ROM image. Both:
 *   050000-051fff  scroll RAM: X of layer 0, 1, then at f00 Y of layer 1, 0
 *   052000-055fff  tile codes of layer 0, 1, colours of layer 0, 1
 *   056000-056fff  sprites, 057000 RAM (GX400)
 *   05a000-05afff  palette: 2048 words
 *   05c001  (w)    sound latch
 *   05c400, 402    DSW0, DSW1 (GX400: 402, 404, and 406 the third DIP)
 *   05cc00-05cc05  IN0, IN1, IN2, active low on the GX400 (and 06 the third
 *                  DIP on the GX456)
 *   05e000-05e00f  (w) two 8-bit addressable latches, bit 0 of each half of
 *                  the data to bit A1-A3: on the high byte 2 the sound CPU's
 *                  interrupt, 7 IRQ4's enable; on the low byte IRQ1's enable
 *                  (GX400: 0 IRQ2's, 1 IRQ1's), 2-3 flip screen
 * The GX400 has IRQ1 at the start of every other vblank, IRQ2 at line 0 and
 * IRQ4 at line 120.
 *
 * A frame here runs from the start of vblank to the start of the next: the
 * interrupt, 24 lines of vblank, then the 240 lines down to the next vblank.
 * The picture is then what MAME draws, in its vblank callback.
 */
#include "sal_internal.h"

#include "sal_bus.h"
#include "m68k.h"

#include <stdlib.h>

sal_t m = {.set = -1};

const uint16_t *sal_fetch_page[256];
const uint16_t *sal_rd_page[512];
uint16_t *sal_wr_page[512];

/* what is not mapped reads as zeros (flash) */
static const uint16_t zero_page[2048];

/* The 4 KB pages of the program ROM kept in SRAM, in order of how much they
 * are read: Lifeforce (Japan) runs 82% of its instructions from the first
 * three (Liu's profile of the game; the host harness's --profile measures
 * it for any set). */
#define NHOT 4
static const uint8_t hot_salamand[NHOT] = {0, 22, 1, 2};
/* The others have not been measured; on the GX400 the ROM is little more than
 * the start-up program, and the games run from RAM. */
static const uint8_t hot_others[NHOT] = {0, 1, 2, 3};

#if SAL_FRAME_STATS
uint32_t sal_prof[SAL_NPROF];
#endif

/* ---------------------------------------------------------------------------
 * The slow side of the bus
 * ------------------------------------------------------------------------ */

static void SAL_HOT(push_event)(uint8_t kind, uint8_t value)
{
    if (m.nevents >= SAL_MAX_EVENTS)
        return;
    sal_event_t *e = &m.events[m.nevents++];
    e->cycle = sal_main_cycle_now();
    e->kind = kind;
    e->value = value;
}

uint32_t SAL_HOT(sal_main_cycle_now)(void)
{
    int32_t cycle = m.frame_cycle + m68k_cycles_run();
    if (cycle < 0)
        cycle = 0;
    else if (cycle >= SAL_MAIN_PER_FRAME)
        cycle = SAL_MAIN_PER_FRAME - 1;
    return (uint32_t)cycle;
}

/* An interrupt line of the 68000: it stays asserted until its enable is
 * cleared. */
static void SAL_HOT(set_irq_line)(int level, int state)
{
    if (state)
        m.irq_lines |= (uint8_t)(1u << level);
    else
        m.irq_lines &= (uint8_t)~(1u << level);
    m68k_set_irq((m.irq_lines & 0x10) ? 4 : (m.irq_lines & 4) ? 2 : (m.irq_lines & 2) ? 1 : 0);
}

static void SAL_HOT(irq_enable_w)(int level, uint8_t *on, unsigned state)
{
    *on = (uint8_t)state;
    if (!state && (m.irq_lines & (1u << level)))
        set_irq_line(level, 0);
}

/* MAME's salamand_intlatch_w, and blkpnthr_intlatch_w, where the first two
 * bits are the other way round */
static void SAL_HOT(intlatch_w)(unsigned v)
{
    const int swap = m.board == SAL_BOARD_GX604;
    irq_enable_w(1, &m.irq1_on, (v >> swap) & 1);
    irq_enable_w(2, &m.irq2_on, (v >> !swap) & 1);
    m.flipx = (v >> 2) & 1;
    m.flipy = (v >> 3) & 1;
}

/* MAME's outlatch_w: the sound CPU's interrupt on the rising edge of bit 3
 * (sound_irq_w) */
static void SAL_HOT(outlatch_w)(unsigned v)
{
    if ((v & 8) && !(m.outlatch & 8))
    {
        push_event(SAL_EV_IRQ, 0);
        m.stats.sound_irqs++;
    }
    m.outlatch = (uint8_t)v;
}

/* The two 74LS259s of the GX456 and GX400 (MAME's outlatch and intlatch) */
static void SAL_HOT(gx_outlatch_w)(unsigned bit, unsigned state)
{
    if (bit == 2)
        outlatch_w(state << 3);
    else if (bit == 7 && m.board == SAL_BOARD_GX400)
        irq_enable_w(4, &m.irq4_on, state);
}

static void SAL_HOT(gx_intlatch_w)(unsigned bit, unsigned state)
{
    const int gx400 = m.board == SAL_BOARD_GX400;
    switch (bit)
    {
    case 0:
        if (gx400)
            irq_enable_w(2, &m.irq2_on, state);
        else
            irq_enable_w(1, &m.irq1_on, state);
        break;
    case 1:
        if (gx400)
            irq_enable_w(1, &m.irq1_on, state);
        break;
    case 2:
        m.flipx = (uint8_t)state;
        break;
    case 3:
        m.flipy = (uint8_t)state;
        break;
    }
}

static void SAL_HOT(soundlatch_w)(unsigned v)
{
    push_event(SAL_EV_LATCH, (uint8_t)v);
    m.stats.latch_writes++;
}

static inline unsigned SAL_HOT(port_system)(void)
{
    unsigned v = 0;
    if (m.inputs & SAL_IN_COIN1)
        v |= 0x01;
    if (m.inputs & SAL_IN_COIN2)
        v |= 0x02;
    if (m.inputs & SAL_IN_SERVICE)
        v |= 0x04;
    if (m.inputs & SAL_IN_START1)
        v |= 0x08;
    if (m.inputs & SAL_IN_START2)
        v |= 0x10;
    return v;
}

static unsigned SAL_HOT(gx_read)(unsigned a)
{
    const int gx400 = m.board == SAL_BOARD_GX400;
    const unsigned low = gx400 ? 0xff : 0; /* the GX400's inputs are active low */
    if (gx400 && a >= 0x020000 && a < 0x028000)
        return m.shared[(a & 0x7fff) >> 1];
    if ((a & ~0xfffu) == 0x05a000)
        return (unsigned)(m.palette[a & 0xffe] << 8) | m.palette[(a & 0xffe) + 1];
    switch (a)
    {
    case 0x05c400:
        return gx400 ? 0 : m.dsw0;
    case 0x05c402:
        return gx400 ? m.dsw0 : m.dsw1;
    case 0x05c404:
        return gx400 ? m.dsw1 : 0;
    case 0x05c406:
        return gx400 ? m.in0_dips : 0;
    case 0x05cc00:
        return port_system() ^ low;
    case 0x05cc02:
        return (m.inputs & 0x7f) ^ low;
    case 0x05cc04:
        return ((m.inputs >> 8) & 0x7f) ^ low;
    case 0x05cc06:
        return gx400 ? 0 : m.in0_dips;
    }
    return 0;
}

/* `mask`: 0xff00, 0x00ff or both, the half of the word written */
static void SAL_HOT(gx_write)(unsigned a, unsigned v, unsigned mask)
{
    if ((a & ~0xfffu) == 0x05a000)
    {
        if (mask & 0xff00)
            m.palette[a & 0xffe] = (uint8_t)(v >> 8);
        if (mask & 0xff)
            m.palette[(a & 0xffe) + 1] = (uint8_t)v;
        m.palette_dirty = 1;
    }
    else if (a >= 0x020000 && a < 0x028000)
    {
        if (m.shared && (mask & 0xff))
            m.shared[(a & 0x7fff) >> 1] = (uint8_t)v;
    }
    else if (a == 0x05c000)
    {
        if (mask & 0xff)
            soundlatch_w(v & 0xff);
    }
    else if (a >= 0x05e000 && a < 0x05e010)
    {
        const unsigned bit = (a >> 1) & 7;
        if (mask & 0xff00)
            gx_outlatch_w(bit, (v >> 8) & 1);
        if (mask & 0xff)
            gx_intlatch_w(bit, v & 1);
    }
}

static inline int SAL_HOT(is_palette)(unsigned a)
{
    return (a >> 13) == (m.board == SAL_BOARD_GX604 ? 0x080000u >> 13 : 0x090000u >> 13);
}

unsigned SAL_HOT(sal_m68k_read16_slow)(unsigned a)
{
    if (sal_gx_sound())
        return gx_read(a & ~1u);
    if (is_palette(a))
        return m.palette[(a & 0x1fff) >> 1];
    if ((a >> 16) == 0x0c)
        switch (a & 0xffff)
        {
        case 0x0002:
            return m.dsw0;
        case 0x2000:
            /* b5 flip screen (DIP), b6 unused, b7 service (DIP): active low;
             * Black Panther's b6-7 are the continue DIPs */
            return m.in0_dips | port_system();
        case 0x2002:
            /* b7: cabinet, upright; Black Panther's service switch, off */
            return (m.inputs & 0x7f) | (m.board == SAL_BOARD_GX604 ? 0x80 : 0);
        case 0x2004:
            return (m.inputs >> 8) & 0x7f;
        case 0x2006:
            return m.dsw1;
        }
    return 0; /* unmapped */
}

void SAL_HOT(sal_m68k_write16_slow)(unsigned a, unsigned v)
{
    if (sal_gx_sound())
    {
        gx_write(a & ~1u, v, 0xffff);
        return;
    }
    if (is_palette(a))
    {
        m.palette[(a & 0x1fff) >> 1] = (uint8_t)v; /* the low byte only */
        m.palette_dirty = 1;
        return;
    }
    switch (a >> 16)
    {
    case 0x0a:
        if ((a & 0xffff) == 0)
        {
            outlatch_w(v >> 8);
            intlatch_w(v & 0xff);
        }
        break;
    case 0x0c:
        if ((a & 0xffff) == 0)
            soundlatch_w(v & 0xff);
        /* 0c0004: the watchdog */
        break;
    }
}

void SAL_HOT(sal_m68k_write8_slow)(unsigned a, unsigned v)
{
    if (sal_gx_sound())
    {
        gx_write(a & ~1u, (v & 0xff) * 0x101, (a & 1) ? 0xff : 0xff00);
        return;
    }
    if (is_palette(a))
    {
        if (a & 1)
        {
            m.palette[(a & 0x1fff) >> 1] = (uint8_t)v;
            m.palette_dirty = 1;
        }
        return;
    }
    switch (a >> 16)
    {
    case 0x0a:
        if ((a & 0xffff) == 0)
            outlatch_w(v);
        else if ((a & 0xffff) == 1)
            intlatch_w(v);
        break;
    case 0x0c:
        if ((a & 0xffff) == 1)
            soundlatch_w(v);
        break;
    }
}

/* The interrupt line stays asserted (MAME's ASSERT_LINE) until the game
 * clears the enable bit of the interrupt latch: an acknowledge only gives the
 * autovector. */
int SAL_HOT(sal_m68k_int_ack)(int level)
{
    (void)level;
    return M68K_INT_ACK_AUTOVECTOR;
}

/* ---------------------------------------------------------------------------
 * Loading: the ROMs into the parts
 * ------------------------------------------------------------------------ */

typedef struct
{
    const sal_set_info_t *s;
    uint8_t *file[64]; /* each file, as it is */
    void *(*alloc)(uint32_t);
} load_t;

static uint8_t *load_dest(void *arg, int i)
{
    load_t *l = (load_t *)arg;
    if (!l->file[i])
        l->file[i] = (uint8_t *)l->alloc(l->s->files[i].size);
    return l->file[i];
}

sal_files_t sal_load(sal_set_id_t set, int v, const sal_io_t *io, const char *dir, void *(*alloc)(uint32_t),
                     void (*free_fn)(void *), const uint8_t **parts)
{
    const sal_set_info_t *s = &sal_sets[set];
    load_t l;
    memset(&l, 0, sizeof(l));
    l.s = s;
    l.alloc = alloc;
    for (int p = 0; p < SAL_P_COUNT; p++)
        parts[p] = NULL;

    const sal_files_t want = sal_variant_files(set, v);
    const sal_files_t got = sal_load_files(set, want, io, dir, load_dest, &l);
    if (got == want)
    {
        uint8_t *built[SAL_P_COUNT];
        for (int p = 0; p < SAL_P_COUNT; p++)
        {
            built[p] = (uint8_t *)alloc(sal_part_size[p]);
            memset(built[p], 0, sal_part_size[p]);
            parts[p] = built[p];
        }
        for (int i = 0; i < s->nfiles; i++)
        {
            if (!(want & ((sal_files_t)1 << i)))
                continue;
            const sal_romfile_t *f = &s->files[i];
            const uint8_t *src = l.file[i];
            if (f->region == SAL_R_MAIN)
            {
                /* the 68000's words in the host's byte order: byte A of the
                 * CPU's ROM is byte A ^ 1 of the part */
                uint8_t *img = built[SAL_P_MAIN];
                for (uint32_t k = 0; k < f->size; k++)
                    img[(f->offset + k * f->skip) ^ 1] = src[k];
            }
            else
            {
                const int p = f->region == SAL_R_SOUND ? SAL_P_SOUND : f->region == SAL_R_VLM ? SAL_P_VLM : SAL_P_PCM;
                memcpy(built[p] + f->offset, src, f->size);
            }
        }
    }
    for (int i = 0; i < s->nfiles; i++)
        if (l.file[i] && free_fn)
            free_fn(l.file[i]);
    return got;
}

/* ---------------------------------------------------------------------------
 * Life cycle
 * ------------------------------------------------------------------------ */

static void clear_pages(void)
{
    for (int p = 0; p < 256; p++)
        sal_fetch_page[p] = zero_page;
    for (int p = 0; p < 512; p++)
    {
        sal_rd_page[p] = NULL;
        sal_wr_page[p] = NULL;
    }
}

/* `bytes` of memory at address a, for reading (code too) and writing */
static void map_ram(uint32_t a, uint32_t bytes, uint16_t *mem)
{
    for (uint32_t o = 0; o < bytes; o += 4096)
    {
        const uint32_t p = (a + o) >> 12;
        sal_rd_page[p] = sal_wr_page[p] = mem + o / 2;
        if (p < 256)
            sal_fetch_page[p] = mem + o / 2;
    }
}

static void map_rom(uint32_t a, uint32_t bytes, const uint16_t *mem)
{
    for (uint32_t o = 0; o < bytes; o += 4096)
        sal_rd_page[(a + o) >> 12] = sal_fetch_page[(a + o) >> 12] = mem + o / 2;
}

/* where the board has the two layers' maps, in words of m.vram and m.scroll */
static void layer(int n, int video, int color, int xscroll, int yscroll)
{
    m.lvideo[n] = m.vram + video;
    m.lcolor[n] = m.vram + color;
    m.lxscroll[n] = m.scroll + xscroll;
    m.lyscroll[n] = m.scroll + yscroll;
}

/* The GX400's RAM beyond what the other boards have, a page of 4 KB at a time,
 * and what the sound CPU shares with the main CPU. In the order of how much
 * they are used (the host harness, a few minutes of each game): 1f000 has the
 * stack and the variables, 70000 the objects of Gradius, 1e000 those of
 * TwinBee; the last seven are read some 20 times a frame at most, or hold code
 * that hardly runs. */
static const uint8_t extra_page[] = {0x1f, 0x70, 0x1e, 0x71, 0, 0x18, 0x19, 0x1a, 0x1b, 0x1c, 0x1d, 0x57, 0x72, 0x73};
#define SHARED_PAGE 0 /* here the shared RAM comes */
#define NEXTRA ((int)sizeof(extra_page))
static uint16_t *extra[NEXTRA];

static int map_board(const sal_set_info_t *s, sal_alloc_fn alloc)
{
    memset(extra, 0, sizeof(extra));
    m.shared = NULL;
    switch (s->board)
    {
    case SAL_BOARD_GX587:
        map_rom(0x000000, 0x80000, m.rom);
        map_ram(0x080000, sizeof(m.ram), m.ram);
        map_ram(0x100000, sizeof(m.vram), m.vram);
        map_ram(0x120000, sizeof(m.charram), m.charram);
        map_ram(0x180000, sizeof(m.spriteram), m.spriteram);
        map_ram(0x190000, sizeof(m.scroll), m.scroll);
        layer(0, 0x800, 0x1800, 0x200, 0x780);
        layer(1, 0x000, 0x1000, 0x000, 0x7c0);
        return 1;
    case SAL_BOARD_GX604:
        map_rom(0x000000, 0x80000, m.rom);
        map_ram(0x090000, sizeof(m.ram), m.ram);
        map_ram(0x100000, sizeof(m.vram), m.vram);
        map_ram(0x104000, 0x2000, m.vram);
        map_ram(0x120000, sizeof(m.charram), m.charram);
        map_ram(0x180000, sizeof(m.scroll), m.scroll);
        map_ram(0x190000, sizeof(m.spriteram), m.spriteram);
        layer(0, 0x1000, 0x000, 0x000, 0x7c0);
        layer(1, 0x1800, 0x800, 0x200, 0x780);
        return 1;
    }
    map_ram(0x050000, sizeof(m.scroll), m.scroll);
    map_ram(0x052000, sizeof(m.vram), m.vram);
    map_ram(0x056000, sizeof(m.spriteram), m.spriteram);
    layer(0, 0x000, 0x1000, 0x000, 0x7c0);
    layer(1, 0x800, 0x1800, 0x200, 0x780);
    if (s->board == SAL_BOARD_GX456)
    {
        map_rom(0x000000, 0x40000, m.rom);
        map_ram(0x040000, sizeof(m.charram), m.charram);
        map_ram(0x060000, sizeof(m.ram), m.ram);
        return 1;
    }
    map_rom(0x000000, 0x10000, m.rom);
    map_rom(0x080000, 0x40000, m.rom + 0x20000);
    map_ram(0x030000, sizeof(m.charram), m.charram);
    /* the program RAM is all of the work RAM the others have, and as much
     * again; 057000; and the add-on's RAM */
    map_ram(0x010000, sizeof(m.ram), m.ram);
    for (int i = 0; i < NEXTRA; i++)
    {
        const uint32_t page = extra_page[i];
        if (page >= 0x70 && !s->workram)
            continue;
        uint16_t *mem = (uint16_t *)alloc(page == SHARED_PAGE ? 0x4000 : 4096, SAL_MEM_RAM);
        if (!mem)
            return 0;
        if (page == SHARED_PAGE)
            m.shared = (uint8_t *)mem;
        else
            map_ram(page << 12, 4096, extra[i] = mem);
    }
    return 1;
}

void sal_init(sal_fmt_t fmt, int samplerate)
{
    m.fmt = fmt;
    m.samplerate = samplerate;
    m.set = -1;
    clear_pages();
}

int sal_start(sal_set_id_t set, int variant, const uint8_t *const *parts, sal_alloc_fn alloc)
{
    if (set < 0 || set >= SAL_SET_COUNT || variant < 0 || variant >= sal_sets[set].nvariants)
        return 0;
    m.rom = (const uint16_t *)parts[SAL_P_MAIN];
    m.rom_sound = parts[SAL_P_SOUND];
    m.rom_vlm = parts[SAL_P_VLM];
    m.rom_pcm = parts[SAL_P_PCM];

    /* the memory map: the ROM, its hottest pages copied into SRAM, the RAM */
    const sal_set_info_t *info = &sal_sets[set];
    m.board = info->board;
    m.vertical = info->vertical;
    sal_stop();
    if (!sal_sound_memory(alloc) || !map_board(info, alloc))
    {
        sal_stop();
        return 0;
    }
    const uint8_t *hot_pages = info->board == SAL_BOARD_GX587 ? hot_salamand : hot_others;
    for (int i = 0; i < NHOT; i++)
    {
        uint16_t *copy = (uint16_t *)alloc(4096, SAL_MEM_SPARE);
        if (!copy)
            break;
        memcpy(copy, m.rom + hot_pages[i] * 2048, 4096);
        sal_fetch_page[hot_pages[i]] = sal_rd_page[hot_pages[i]] = copy;
    }

    uint8_t dips[SAL_DIP_PORTS];
    sal_dip_defaults(set, variant, dips);
    sal_set_dips(dips);
    m.set = set;
    m.variant = variant;

    static int cpu_done;
    if (!cpu_done)
    {
        m68k_init();
        m68k_set_cpu_type(M68K_CPU_TYPE_68000);
        cpu_done = 1;
    }
    sal_video_init();
    sal_sound_start();
    sal_reset();
    return 1;
}

void sal_stop(void)
{
    m.set = -1;
    m.shared = NULL;
    clear_pages();
}

int sal_vertical(void)
{
    return m.set >= 0 && m.vertical;
}

int sal_running(void)
{
    return m.set;
}

const sal_stats_t *sal_stats(void)
{
    m.stats.main_pc = m68k_get_reg(NULL, M68K_REG_PC);
    return &m.stats;
}

void sal_set_dips(const uint8_t *ports)
{
    m.dsw0 = ports[SAL_DIP_DSW0];
    m.dsw1 = ports[SAL_DIP_DSW1];
    m.in0_dips = ports[SAL_DIP_IN0];
}

void sal_reset(void)
{
    if (m.set < 0)
        return;
    memset(m.ram, 0, sizeof(m.ram));
    memset(m.vram, 0, sizeof(m.vram));
    memset(m.charram, 0, sizeof(m.charram));
    memset(m.spriteram, 0, sizeof(m.spriteram));
    memset(m.scroll, 0, sizeof(m.scroll));
    memset(m.palette, 0, sizeof(m.palette));
    for (int i = 0; i < NEXTRA; i++)
        if (extra[i])
            memset(extra[i], 0, 4096);
    if (m.shared)
        memset(m.shared, 0, 0x4000);
    m.palette_dirty = 1;
    m.nevents = 0;
    m.frame_cycle = 0;
    m.frame = 0;
    memset(&m.stats, 0, sizeof(m.stats));
    /* MAME's machine_reset: both latches cleared */
    m.outlatch = 0;
    m.irq1_on = m.irq2_on = m.irq4_on = 0;
    m.flipx = m.flipy = 0;
    m.irq_lines = 0;
    m68k_set_irq(0);
    sal_video_reset();
    m68k_pulse_reset();
}

/* ---------------------------------------------------------------------------
 * Running
 * ------------------------------------------------------------------------ */

/* Runs the main CPU for `cycles`, carrying the overshoot of the instruction
 * that crossed the end into the next slice. */
static int32_t debt;

static void SAL_HOT(run_main)(int32_t base, int32_t cycles)
{
    m.frame_cycle = base;
    const int32_t target = cycles - debt;
    if (target <= 0)
    {
        debt -= cycles;
        return;
    }
    const int used = m68k_execute(target);
    debt = used - target;
}

void SAL_HOT(sal_run_frame)(uint32_t inputs)
{
    if (m.set < 0)
        return;
    m.inputs = inputs;
    m.nevents = 0;
    SAL_PROF_START(t0);
    /* the start of vblank: the interrupt (MAME's vblank_irq1 and
     * vblank_irq2; the GX400's IRQ1 only every other frame) */
    if (m.board == SAL_BOARD_GX604)
    {
        if (m.irq2_on)
            set_irq_line(2, 1);
    }
    else if (m.irq1_on && !(m.board == SAL_BOARD_GX400 && (m.frame & 1)))
        set_irq_line(1, 1);
    m.frame++;
    const int32_t line0 = (SAL_LINES - SAL_VBLANK_LINE) * SAL_MAIN_PER_LINE;
    run_main(0, line0);
    /* the picture, down to the next vblank */
    if (m.board == SAL_BOARD_GX400)
    {
        if (m.irq2_on)
            set_irq_line(2, 1);
        run_main(line0, 120 * SAL_MAIN_PER_LINE);
        if (m.irq4_on)
            set_irq_line(4, 1);
        run_main(line0 + 120 * SAL_MAIN_PER_LINE, (SAL_VBLANK_LINE - 120) * SAL_MAIN_PER_LINE);
    }
    else
        run_main(line0, SAL_VBLANK_LINE * SAL_MAIN_PER_LINE);
    SAL_PROF_ADD(0, t0);
}

int sal_take_events(const sal_event_t **events)
{
    *events = m.events;
    return m.nevents;
}
