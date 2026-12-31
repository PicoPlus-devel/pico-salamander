/*
 * The controllers onto the cabinet; see sal_input.h. After pico-1943's
 * c1943_input.c.
 */
#include "sal_input.h"

#include <string.h>

#include "sal.h"

/* A coin switch is a pulse: held this many frames. */
#define COIN_FRAMES 6

void sal_pads_reset(sal_pads_t *s)
{
    s->prev = s->prev2 = ~0u;
    s->select_used = s->select2_used = 1;
    s->coin = s->coin2 = 0;
    s->wait_release = 1;
}

int sal_pads_buttons(int set, int variant)
{
    /* by MAME's name, whatever the order of the variants */
    if (set == SAL_SET_LIFEFRCE && variant >= 0 && variant < sal_sets[set].nvariants &&
        !strcmp(sal_sets[set].variant_set[variant], "lifefrcej"))
        return SAL_BUTTONS_LIFEFRCEJ;
    return set >= 0 && set < SAL_SET_COUNT ? sal_sets[set].buttons : SAL_BUTTONS_TWO;
}

uint32_t sal_pads_roles(uint32_t pad, int snes_layout)
{
    if (snes_layout)
        return pad;
    uint32_t r = pad & ~(uint32_t)(SAL_PAD_A | SAL_PAD_B | SAL_PAD_Y);
    if (pad & SAL_PAD_B)
        r |= SAL_PAD_Y;
    if (pad & SAL_PAD_A)
        r |= SAL_PAD_B;
    if (pad & SAL_PAD_Y)
        r |= SAL_PAD_A;
    return r;
}

/* One player's buttons by role (sal_pads_roles()) to the cabinet's. */
static uint32_t player(uint32_t pad, int rapid, int rapid_phase, int buttons)
{
    /* the cabinet's button for shoot, the power-up and the third role, by
     * SAL_BUTTONS_*: see sal.h */
    static const uint8_t roles[][3] = {
        [SAL_BUTTONS_TWO] = {SAL_IN_B1, SAL_IN_B2, SAL_IN_B1},
        [SAL_BUTTONS_LIFEFRCEJ] = {SAL_IN_B2, SAL_IN_B1, SAL_IN_B3},
        [SAL_BUTTONS_GRADIUS] = {SAL_IN_B3 | SAL_IN_B2, SAL_IN_B1, SAL_IN_B2},
        [SAL_BUTTONS_THREE] = {SAL_IN_B1, SAL_IN_B2, SAL_IN_B3},
    };
    const uint32_t shoot = roles[buttons][0], power = roles[buttons][1], third = roles[buttons][2];
    uint32_t in = 0;
    if (pad & SAL_PAD_RIGHT)
        in |= SAL_IN_RIGHT;
    if (pad & SAL_PAD_LEFT)
        in |= SAL_IN_LEFT;
    if (pad & SAL_PAD_DOWN)
        in |= SAL_IN_DOWN;
    if (pad & SAL_PAD_UP)
        in |= SAL_IN_UP;
    if ((pad & SAL_PAD_Y) && (!rapid || rapid_phase))
        in |= shoot;
    if (pad & SAL_PAD_B)
        in |= power;
    /* the third button: the missile, or shoot in the games without one */
    if (pad & (SAL_PAD_A | SAL_PAD_X))
        in |= third;
    return in;
}

uint32_t sal_pads_map(sal_pads_t *s, uint32_t p1, uint32_t p2, uint32_t g1, uint32_t g2, int rapid, int *settings,
                      int *fps)
{
    const uint32_t combo = SAL_PAD_SELECT | SAL_PAD_START;
    const uint32_t pushed = p1 & ~s->prev;
    s->frame++;
    *settings = (p1 & combo) == combo && (s->prev & combo) != combo;
    *fps = (p1 & SAL_PAD_START) && (pushed & SAL_PAD_A);

    if (p1 & SAL_PAD_SELECT)
    {
        if (p1 & ~(uint32_t)SAL_PAD_SELECT)
            s->select_used = 1;
    }
    else if (s->prev & SAL_PAD_SELECT)
    {
        if (!s->select_used)
            s->coin = COIN_FRAMES;
        s->select_used = 0;
    }
    if (pushed & SAL_PAD_COIN)
        s->coin = COIN_FRAMES;
    /* the second controller's SELECT: a coin in the second slot */
    if (p2 & SAL_PAD_SELECT)
    {
        if (p2 & ~(uint32_t)SAL_PAD_SELECT)
            s->select2_used = 1;
    }
    else if (s->prev2 & SAL_PAD_SELECT)
    {
        if (!s->select2_used)
            s->coin2 = COIN_FRAMES;
        s->select2_used = 0;
    }
    s->prev = p1;
    s->prev2 = p2;

    if (s->wait_release)
    {
        s->wait_release = (p1 | p2) != 0;
        s->coin = s->coin2 = 0;
        return 0;
    }

    uint32_t in = 0;
    if (s->coin > 0)
    {
        s->coin--;
        in |= SAL_IN_COIN1;
    }
    if (s->coin2 > 0)
    {
        s->coin2--;
        in |= SAL_IN_COIN2;
    }
    if (p1 & SAL_PAD_SELECT)
        return in; /* a modifier combination, not game input */
    if (p2 & SAL_PAD_SELECT)
        p2 = g2 = 0; /* the same on the second controller */

    const int rapid_phase = (s->frame & 4) != 0;
    if ((p1 & SAL_PAD_START) && !(p1 & SAL_PAD_A))
        in |= SAL_IN_START1;
    if ((p2 & SAL_PAD_START) || (p1 & SAL_PAD_START2))
        in |= SAL_IN_START2;
    /* while START is held, A toggles the frame rate: the face buttons, which
     * may play A on another role, do not play */
    if (p1 & SAL_PAD_START)
        g1 &= ~(uint32_t)(SAL_PAD_A | SAL_PAD_B | SAL_PAD_X | SAL_PAD_Y);
    in |= player(g1, rapid, rapid_phase, s->buttons);
    in |= SAL_IN_P2(player(g2, rapid, rapid_phase, s->buttons));
    return in;
}
