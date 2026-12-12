/*
 * The controllers onto the cabinet, shared by the board (main.cpp) and the
 * host harness, so that both behave the same.
 *
 * The game reads the face buttons by role (sal_pads_roles()), named here as a
 * pad with four face buttons has them in the SNES button layout:
 *
 *   d-pad        joystick (8-way)
 *   Y            shoot (Salamander: shoot and missile)
 *   B            power-up
 *   A            missile in Lifeforce Japan, which has a third button
 *                (sal_pads_t.three_buttons); else shoot, as Y
 *   X            as A
 *
 * Lifeforce Japan shoots with the cabinet's button 2 and takes the power-up
 * with button 1, the other versions the other way round (sal.h); the roles
 * above are the same in all of them.
 *
 * A pad with two face buttons (NES) or a keyboard plays Y on its B and B on
 * its A, so that B shoots and A powers up; so does a pad with four in the NES
 * button layout (the Button Layout setting, NES by default), which plays A on
 * its Y.
 *
 * The rest goes by the pad's own buttons:
 *   SELECT       coin, when released, unless another button was pressed
 *                while it was held (SELECT + START opens the settings menu)
 *   START        1 player start; START on the second controller: 2 players
 *   START + A    shows or hides the frame rate; while START is held, the
 *                face buttons do not play
 *
 * The second controller plays player 2; its SELECT inserts a coin in the
 * second slot, the same way. Rapid fire, when set (Rapid Fire on B, named
 * for a NES pad), applies to Y: 4 frames pressed, 4 released.
 */
#ifndef SAL_INPUT_H
#define SAL_INPUT_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Pad buttons: those of io::GamePadState mapped by the board, the host's
 * keyboard (host_sdl.h uses the same bits). */
#define SAL_PAD_A 0x001
#define SAL_PAD_B 0x002
#define SAL_PAD_X 0x004
#define SAL_PAD_Y 0x008
#define SAL_PAD_SELECT 0x010
#define SAL_PAD_START 0x020
#define SAL_PAD_UP 0x040
#define SAL_PAD_DOWN 0x080
#define SAL_PAD_LEFT 0x100
#define SAL_PAD_RIGHT 0x200
#define SAL_PAD_COIN 0x400   /* a coin key of its own (host: 5) */
#define SAL_PAD_START2 0x800 /* a 2 player start key (host: 2) */

typedef struct
{
    uint32_t prev, prev2;
    int select_used, select2_used;
    int coin, coin2;
    int wait_release;
    uint32_t frame;
    int three_buttons; /* Lifeforce Japan: buttons 1 and 2 swapped, A and X
                          the third button, the missile, not shoot
                          (sal_pads_three_buttons()); kept by sal_pads_reset */
} sal_pads_t;

/* Clears the state; buttons held now count only once released (after the
 * settings menu, which returns with buttons still down). */
void sal_pads_reset(sal_pads_t *s);

/* Whether a set's variant has the third button (MAME's lifefrcej, Lifeforce
 * Japan), for sal_pads_t.three_buttons. */
int sal_pads_three_buttons(int set, int variant);

/* A pad's buttons by role (see above): as they are for a pad with four face
 * buttons in the SNES button layout (snes_layout), else B plays Y, A plays B
 * and Y plays A. */
uint32_t sal_pads_roles(uint32_t pad, int snes_layout);

/* One frame: the two controllers to SAL_IN_* bits. p1 and p2 are the pads'
 * own buttons (coin, start, the menu), g1 and g2 the same by role
 * (sal_pads_roles(), for each pad), which the game plays. *settings is set
 * when SELECT + START was pressed, *fps when START + A was. */
uint32_t sal_pads_map(sal_pads_t *s, uint32_t p1, uint32_t p2, uint32_t g1, uint32_t g2, int rapid, int *settings,
                      int *fps);

#ifdef __cplusplus
}
#endif

#endif
