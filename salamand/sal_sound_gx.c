/*
 * The sound board of the GX456 (Nemesis) and the GX400 (Gradius, TwinBee,
 * Galactic Warriors), after MAME's konami/nemesis.cpp, ay8910.cpp and
 * k005289.cpp (license BSD-3-Clause, copyright-holders Bryan McPhail, Couriersud).
 *
 * Sound CPU (Z80, 1.789772 MHz):
 *   0000-3fff  ROM (GX400: 8 KB)
 *   4000-47ff  RAM (GX400: 4000-7fff, shared with the main CPU)
 *   8000-87ff  GX400: RAM the VLM5030 speaks from
 *   a000-afff  (w) K005289: the pitch of voice 1, as the address
 *   c000-cfff  (w) the same of voice 2
 *   e000 | 78  (w) GX400, VLM5030, the address: b3 falling latches the data,
 *              b5 start, b6 reset
 *   e001  (r)  the latch the main CPU writes
 *   e003, e004 (w) K005289: a voice takes its pitch
 *   e005, e006 (w) register of AY 2, 1;  e205, e086 (r) their data;
 *   e405, e106 (w) their data
 *   e007 | 1ff8 (w) the address: b11 a low-pass filter on AY 2
 * AY 1's port A reads a timer (b0-3, the CPU's clock / 512) and the speech
 * chip's busy flag (b5); AY 2's ports are the volume and waveform of the two
 * voices of the K005289. The interrupt comes from the main CPU; the GX400
 * has an NMI every vblank.
 *
 * As in sal_sound.c, a frame of this board is run after the main CPU's frame.
 * On the GX400 the two share RAM: the sound CPU then sees what the main CPU
 * wrote up to the end of the frame, and the main CPU sees the sound CPU's
 * writes a frame later.
 */
#include <math.h>

#include "sal_internal.h"
#include "vlm5030.h"

#define GX_CLOCK 1789772        /* the CPU and the AYs */
#define GX_PER_FRAME 29531      /* the CPU's cycles in a frame of 384 x 264 / 6.144 MHz */
#define GX_PER_LINE 112
#define K005289_CLOCK 3579545
#define VLM_CLOCK 3579545
#define MAX_CHUNK 64

/* --- AY-3-8910 -------------------------------------------------------------- */

typedef struct
{
    uint8_t regs[16], sel;
    uint16_t period[3], count[3];
    uint8_t out[3];
    uint8_t noise_count, prescale;
    uint32_t rng;
    uint32_t env_period, env_count;
    int8_t env_step;
    uint8_t env_attack, env_hold, env_alternate, env_holding;
    uint32_t frac; /* 16.16 of a step (8 clocks) */
} ay_t;

/* MAME's levels of the AY-3-8910 with its load of 1 kohm, normalised
 * (AY8910_LEGACY_OUTPUT). AY 2's outputs are apart: a channel's level is
 * build_single_table's, 0..16384 here. AY 1's are tied together, and the level
 * is that of the sum of the conductances (build_3D_table): ay_cond, in units
 * of 1e-8 S, and mix_tied(). */
static uint16_t ay_vol[16];
static uint16_t ay_cond[16];
#define COND_LOAD 100038 /* 1/1000 + 3/8000000 */
static int32_t tied_min, tied_gain;

static void make_ay_table(void)
{
    static const double res[16] = {15950, 15350, 15090, 14760, 14275, 13620, 12890, 11370,
                                   10600, 8590,  7190,  5985,  4820,  3945,  3017,  2345};
    double t[16];
    for (int i = 0; i < 16; i++)
    {
        t[i] = (1.0 / res[i] + 1.0 / 800000) / (1.0 / 8000000 + 1.0 / 1000 + 1.0 / res[i] + 1.0 / 800000);
        ay_cond[i] = (uint16_t)(1e8 / res[i] + 125 + 0.5);
    }
    for (int i = 0; i < 16; i++)
        ay_vol[i] = (uint16_t)(16384 * (t[i] - t[0]) / (t[15] - t[0]) + 0.5);
    const uint32_t lo = 3u * ay_cond[0], hi = 3u * ay_cond[15];
    tied_min = (int32_t)((lo << 14) / (lo + COND_LOAD));
    /* three times full scale, at 0.2; Q8 */
    tied_gain = (int32_t)(0.6 * 32768 * 256 / ((int32_t)((hi << 14) / (hi + COND_LOAD)) - tied_min));
}

static inline int32_t SAL_HOT(mix_tied)(uint32_t cond)
{
    return ((int32_t)((cond << 14) / (cond + COND_LOAD)) - tied_min) * tied_gain >> 8;
}

/* --- K005289 ---------------------------------------------------------------- */

typedef struct
{
    int32_t counter; /* clocks to the next step, 16.16 below */
    uint16_t pitch, frequency;
    uint8_t waveform, volume;
} voice_t;

typedef struct
{
    z80_t cpu;
    uint8_t ram[0x800]; /* 4000 on the GX456, 8000 (voice RAM) on the GX400 */
    uint8_t latch;
    ay_t ay[2];
    voice_t voice[2];
    vlm5030_t vlm;
    uint16_t speech;
    int filter;     /* the coefficient, 65536 none */
    int filter_on;  /* the coefficient with the capacitor in */
    int32_t lp[3];
    int32_t dc;
    uint32_t cycles; /* the CPU's, for the timer: at the start of the slice */

    int16_t *out;
    int nout, pos;
    int32_t frame_cycle, slice_start;
    uint32_t idle_cycles;
} gx_t;

static gx_t *board; /* from sal_gx_sound_memory() */
#define gx (*board)

extern int sal_snd_mask; /* the host's: here bit 0 the AYs, 1 the K005289, 2 the VLM5030 */

static inline int32_t SAL_HOT(run_cycles)(void)
{
    return gx.slice_start - gx.cpu.icount;
}

static inline int SAL_HOT(sample_now)(void)
{
    int32_t cycle = gx.frame_cycle + run_cycles();
    if (cycle < 0)
        cycle = 0;
    return (int)(((uint32_t)cycle * (uint32_t)gx.nout) / GX_PER_FRAME);
}

/* A sample of an AY: each channel's level averaged over the steps in it. */
static inline void SAL_HOT(ay_sample)(ay_t *a, uint32_t step, int32_t *level, const uint16_t *table)
{
    a->frac += step;
    const int n = (int)(a->frac >> 16);
    a->frac &= 0xffff;
    level[0] = level[1] = level[2] = 0;
    if (!n)
        return; /* never: a sample is five steps */
    const unsigned mixer = a->regs[7];
    int noise_period = a->regs[6] & 0x1f;
    if (!noise_period)
        noise_period = 1;
    for (int s = 0; s < n; s++)
    {
        for (int c = 0; c < 3; c++)
            if (++a->count[c] >= a->period[c])
            {
                a->count[c] = 0;
                a->out[c] ^= 1;
            }
        if (++a->noise_count >= noise_period)
        {
            a->noise_count = 0;
            a->prescale ^= 1;
            if (!a->prescale)
                a->rng = (a->rng >> 1) | (((a->rng ^ (a->rng >> 3)) & 1) << 16);
        }
        if (!a->env_holding && ++a->env_count >= a->env_period * 2)
        {
            a->env_count = 0;
            if (--a->env_step < 0)
            {
                if (a->env_hold)
                {
                    if (a->env_alternate)
                        a->env_attack ^= 15;
                    a->env_holding = 1;
                    a->env_step = 0;
                }
                else
                {
                    if (a->env_alternate)
                        a->env_attack ^= 15;
                    a->env_step = 15;
                }
            }
        }
        const unsigned noise = a->rng & 1;
        for (int c = 0; c < 3; c++)
        {
            const unsigned v = a->regs[8 + c];
            if ((a->out[c] | ((mixer >> c) & 1)) & (noise | ((mixer >> (c + 3)) & 1)))
                level[c] += table[(v & 0x10) ? (unsigned)(a->env_step ^ a->env_attack) & 15 : v & 15];
            else
                level[c] += table[0];
        }
    }
    for (int c = 0; c < 3; c++)
        level[c] /= n;
}

/* A voice's sample, averaged over the chip's clocks in it: sum of
 * (wave - 8) x volume over `clocks`, 8 fractional bits. */
static int32_t SAL_HOT(voice_sample)(voice_t *v, const uint8_t *prom, int32_t clocks)
{
    if (!v->volume)
        return 0;
    const int32_t period = (int32_t)(v->frequency + 1) << 8;
    if (v->frequency < 8)
        return 0; /* beyond hearing: its average, which the output drops */
    int32_t sum = 0, left = clocks;
    while (left > 0)
    {
        const int32_t n = v->counter < left ? v->counter : left;
        sum += ((prom[v->waveform] & 15) - 8) * n;
        left -= n;
        v->counter -= n;
        if (v->counter <= 0)
        {
            v->waveform = (uint8_t)((v->waveform & 0xe0) | ((v->waveform + 1) & 0x1f));
            v->counter = period;
        }
    }
    return sum / (clocks >> 8) * v->volume;
}

static void SAL_HOT(render_upto)(int upto)
{
    if (upto > gx.nout)
        upto = gx.nout;
    const uint32_t ay_step = (uint32_t)(((uint64_t)GX_CLOCK << 13) / (uint32_t)m.samplerate);
    const int32_t clocks = (int32_t)(((uint64_t)K005289_CLOCK << 8) / (uint32_t)m.samplerate);
    const int speech = m.board == SAL_BOARD_GX400;
    while (gx.pos < upto)
    {
        int n = upto - gx.pos;
        if (n > MAX_CHUNK)
            n = MAX_CHUNK;
        int32_t v[MAX_CHUNK];
        for (int i = 0; i < n; i++)
            v[i] = 0;
        if (speech)
            vlm5030_render(&gx.vlm, v, n);
        int16_t *out = gx.out + 2 * gx.pos;
        for (int i = 0; i < n; i++)
        {
            int32_t a[3], b[3];
            ay_sample(&gx.ay[0], ay_step, a, ay_cond);
            ay_sample(&gx.ay[1], ay_step, b, ay_vol);
            /* AY 1, then AY 2's channels behind the filter */
            int32_t s = mix_tied((uint32_t)(a[0] + a[1] + a[2]));
            for (int c = 0; c < 3; c++)
            {
                gx.lp[c] += (int32_t)(((int64_t)(b[c] * 16 - gx.lp[c]) * gx.filter) >> 16);
                s += gx.lp[c] >> 4;
            }
            if (!(sal_snd_mask & 1))
                s = 0;
            /* the K005289: 4 bits x volume / 512 at 0.35 */
            const int32_t k = voice_sample(&gx.voice[0], m.rom_pcm, clocks) +
                              voice_sample(&gx.voice[1], m.rom_pcm + 0x100, clocks);
            if (sal_snd_mask & 2)
                s += (k * 23) >> 8;
            if (sal_snd_mask & 4)
                s += v[i] * 45; /* 0.70 */
            gx.dc += (s * 256 - gx.dc) >> 10;
            s -= gx.dc >> 8;
            out[2 * i] = out[2 * i + 1] = (int16_t)(s > 32767 ? 32767 : s < -32768 ? -32768 : s);
        }
        gx.pos += n;
    }
}

/* --- The chips' registers ----------------------------------------------------- */

static void SAL_HOT(control_w)(int v, uint8_t data)
{
    gx.voice[v].volume = data & 15;
    gx.voice[v].waveform = (uint8_t)((gx.voice[v].waveform & 0x1f) | (data & 0xe0));
}

static void SAL_HOT(ay_write)(int chip, uint8_t v)
{
    ay_t *a = &gx.ay[chip];
    const int r = a->sel;
    if (r > 15)
        return;
    const uint8_t was = a->regs[7];
    a->regs[r] = v;
    switch (r)
    {
    case 0: case 1: case 2: case 3: case 4: case 5:
    {
        const int c = r >> 1;
        const int period = a->regs[2 * c] | ((a->regs[2 * c + 1] & 15) << 8);
        a->period[c] = (uint16_t)(period ? period : 1);
        break;
    }
    case 7:
        if (chip == 1)
        {
            /* a port turned to input reads high to what it drives */
            if ((was ^ v) & 0x40)
                control_w(0, (v & 0x40) ? a->regs[14] : 0xff);
            if ((was ^ v) & 0x80)
                control_w(1, (v & 0x80) ? a->regs[15] : 0xff);
        }
        break;
    case 11: case 12:
        a->env_period = a->regs[11] | ((uint32_t)a->regs[12] << 8);
        if (!a->env_period)
            a->env_period = 1;
        break;
    case 13:
        a->env_attack = (v & 4) ? 15 : 0;
        if (!(v & 8))
        {
            a->env_hold = 1;
            a->env_alternate = a->env_attack;
        }
        else
        {
            a->env_hold = v & 1;
            a->env_alternate = v & 2;
        }
        a->env_step = 15;
        a->env_holding = 0;
        a->env_count = 0;
        break;
    case 14:
        if (chip == 1 && (a->regs[7] & 0x40))
            control_w(0, v);
        break;
    case 15:
        if (chip == 1 && (a->regs[7] & 0x80))
            control_w(1, v);
        break;
    }
}

static uint8_t SAL_HOT(ay_read)(int chip)
{
    const ay_t *a = &gx.ay[chip];
    if (a->sel > 15)
        return 0xff;
    if (a->sel == 14 && chip == 0)
    {
        uint8_t v = (uint8_t)(0xd0 | (((gx.cycles + (uint32_t)run_cycles()) >> 9) & 15));
        if (m.board == SAL_BOARD_GX400)
        {
            render_upto(sample_now());
            if (vlm5030_bsy_r(&gx.vlm))
                v |= 0x20;
        }
        return v;
    }
    static const uint8_t mask[16] = {0xff, 0x0f, 0xff, 0x0f, 0xff, 0x0f, 0x1f, 0xff,
                                     0x1f, 0x1f, 0x1f, 0xff, 0xff, 0x0f, 0xff, 0xff};
    return a->regs[a->sel] & mask[a->sel];
}

/* --- The sound CPU's memory ---------------------------------------------------- */

static uint8_t SAL_HOT(s_read)(z80_t *cpu, uint16_t addr)
{
    (void)cpu;
    switch (addr)
    {
    case 0xe001:
        return gx.latch;
    case 0xe086:
        return ay_read(0);
    case 0xe205:
        return ay_read(1);
    }
    return 0;
}

static void SAL_HOT(s_write)(z80_t *cpu, uint16_t addr, uint8_t value)
{
    (void)cpu;
    switch (addr & 0xf000)
    {
    case 0xa000:
        gx.voice[0].pitch = (uint16_t)(0xfff - (addr & 0xfff));
        return;
    case 0xc000:
        gx.voice[1].pitch = (uint16_t)(0xfff - (addr & 0xfff));
        return;
    }
    if (addr < 0xe000)
        return;
    switch (addr)
    {
    case 0xe003:
    case 0xe004:
    {
        render_upto(sample_now());
        voice_t *v = &gx.voice[addr - 0xe003];
        v->frequency = v->pitch;
        const int32_t period = (int32_t)(v->frequency + 1) << 8;
        if (v->counter > period)
            v->counter = period;
        return;
    }
    case 0xe005:
        gx.ay[1].sel = value;
        return;
    case 0xe006:
        gx.ay[0].sel = value;
        return;
    case 0xe106:
        render_upto(sample_now());
        ay_write(0, value);
        return;
    case 0xe405:
        render_upto(sample_now());
        ay_write(1, value);
        return;
    }
    const int gx400 = m.board == SAL_BOARD_GX400;
    if (gx400 ? (addr & 0xe007) == 0xe007 : addr == 0xe007)
    {
        render_upto(sample_now());
        gx.filter = ((addr - 0xe007) & 0x800) ? gx.filter_on : 65536;
    }
    else if (gx400 && (addr & 0xff87) == 0xe000)
    {
        render_upto(sample_now());
        const unsigned o = addr & 0x78;
        if (!(o & 8) && (gx.speech & 8))
            vlm5030_data_w(&gx.vlm, value);
        vlm5030_st_w(&gx.vlm, (o >> 5) & 1);
        vlm5030_rst_w(&gx.vlm, (o >> 6) & 1);
        gx.speech = (uint16_t)o;
    }
}

static uint8_t s_in(z80_t *cpu, uint16_t port)
{
    (void)cpu;
    (void)port;
    return 0xff;
}

static void s_out(z80_t *cpu, uint16_t port, uint8_t value)
{
    (void)cpu;
    (void)port;
    (void)value;
}

/* --- Life cycle ----------------------------------------------------------------- */

int sal_gx_sound_memory(sal_alloc_fn alloc)
{
    board = (gx_t *)alloc(sizeof(gx_t), SAL_MEM_SRAM);
    if (!board)
        return 0;
    memset(board, 0, sizeof(*board));
    return 1;
}

void sal_gx_sound_start(void)
{
    make_ay_table();
    /* 1356 and 10000 ohms in parallel with 33 nF */
    gx.filter_on = (int)(65536 * (1 - exp(-1 / (1356.0 * 10000 / 11356 * 33e-9) / m.samplerate)));
    /* the chip speaks from the 2 KB of RAM at 8000 */
    vlm5030_init(&gx.vlm, gx.ram, sizeof(gx.ram), VLM_CLOCK, (uint32_t)m.samplerate);
    sal_gx_sound_reset();
}

void sal_gx_sound_reset(void)
{
    z80_t *cpu = &gx.cpu;
    memset(gx.ram, 0, sizeof(gx.ram));
    gx.latch = 0;
    gx.speech = 0;
    gx.filter = 65536;
    gx.lp[0] = gx.lp[1] = gx.lp[2] = 0;
    gx.dc = 0;
    gx.cycles = 0;
    memset(gx.ay, 0, sizeof(gx.ay));
    memset(gx.voice, 0, sizeof(gx.voice));
    for (int i = 0; i < 2; i++)
    {
        ay_t *a = &gx.ay[i];
        a->period[0] = a->period[1] = a->period[2] = 1;
        a->env_period = 1;
        a->env_holding = 1;
        a->rng = 1;
        gx.voice[i].volume = 15; /* the ports start as inputs */
        gx.voice[i].waveform = 0xe0;
    }
    z80_init(cpu);
    z80_reset(cpu);
    for (int p = 0; p < 256; p++)
        cpu->rd_page[p] = cpu->wr_page[p] = NULL;
    if (m.board == SAL_BOARD_GX400)
    {
        for (int p = 0; p < 0x20; p++)
            cpu->rd_page[p] = m.rom_sound + p * 256;
        for (int p = 0; p < 0x40; p++)
            cpu->rd_page[0x40 + p] = cpu->wr_page[0x40 + p] = m.shared + p * 256;
        for (int p = 0; p < 8; p++)
            cpu->rd_page[0x80 + p] = cpu->wr_page[0x80 + p] = gx.ram + p * 256;
    }
    else
    {
        for (int p = 0; p < 0x40; p++)
            cpu->rd_page[p] = m.rom_sound + p * 256;
        for (int p = 0; p < 8; p++)
            cpu->rd_page[0x40 + p] = cpu->wr_page[0x40 + p] = gx.ram + p * 256;
    }
    cpu->read = s_read;
    cpu->write = s_write;
    cpu->in = s_in;
    cpu->out = s_out;
    vlm5030_reset(&gx.vlm);
}

/* --- A frame -------------------------------------------------------------------- */

static void SAL_HOT(run_sound)(int cycles)
{
    z80_t *cpu = &gx.cpu;
    while (cycles > 0)
    {
        const int n = cycles < GX_PER_LINE ? cycles : GX_PER_LINE;
        gx.slice_start = cpu->icount + n;
        z80_run(cpu, n);
        gx.cycles += (uint32_t)run_cycles();
        gx.slice_start = cpu->icount;
        gx.frame_cycle += n;
        cycles -= n;
    }
}

/* A main CPU cycle of the frame as a sound CPU cycle: 29531 / 152064. */
static inline int32_t SAL_HOT(sound_cycle)(uint32_t main_cycle)
{
    return (int32_t)(((main_cycle >> 2) * (uint32_t)GX_PER_FRAME) / (SAL_MAIN_PER_FRAME / 4));
}

void SAL_HOT(sal_gx_sound_frame)(const sal_event_t *events, int nevents, int16_t *audio, int n)
{
    gx.out = audio;
    gx.nout = n;
    gx.pos = 0;
    gx.frame_cycle = 0;
    gx.slice_start = gx.cpu.icount;

    SAL_PROF_START(t0);
    if (m.board == SAL_BOARD_GX400)
    {
        /* the vblank, at the start of the frame */
        z80_set_nmi_line(&gx.cpu, 1);
        z80_set_nmi_line(&gx.cpu, 0);
    }
    int ev = 0;
    int32_t t = 0;
    while (t < GX_PER_FRAME)
    {
        int32_t until = GX_PER_FRAME;
        if (ev < nevents && sound_cycle(events[ev].cycle) < until)
            until = sound_cycle(events[ev].cycle);
        run_sound(until - t);
        t = until;
        while (ev < nevents && sound_cycle(events[ev].cycle) <= t)
        {
            const sal_event_t *e = &events[ev++];
            if (e->kind == SAL_EV_LATCH)
                gx.latch = e->value;
            else if (e->kind == SAL_EV_IRQ)
                z80_hold_irq(&gx.cpu, 0xff);
        }
    }
    render_upto(n);
    SAL_PROF_ADD(1, t0);
    m.stats.sound_pc = gx.cpu.pc.w;
    m.stats.sound_idle_cycles = 0;
}
