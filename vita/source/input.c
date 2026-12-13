#include "input.h"

#include <psp2/ctrl.h>
#include <string.h>
#include <math.h>

static SceCtrlData prev;
static int prev_valid = 0;

/* Approved Vita layout:
 *   left stick / dpad -> move
 *   Cross             -> jump and menu confirm
 *   Circle            -> cancel / back
 *   L1/L2             -> close attack
 *   R1/R2             -> shoot
 *   Start             -> menu
 *   Square            -> gallery x1/x2 swap
 */
void input_init(void)
{
    sceCtrlSetSamplingMode(SCE_CTRL_MODE_ANALOG);
    memset(&prev, 0, sizeof(prev));
}

static int held(unsigned int buttons, unsigned int mask)
{
    return (buttons & mask) ? 1 : 0;
}

void input_poll(Input *in)
{
    SceCtrlData pad;
    memset(&pad, 0, sizeof(pad));
    sceCtrlPeekBufferPositive(0, &pad, 1);
    unsigned int b = pad.buttons;
    unsigned int pb = prev_valid ? prev.buttons : 0;

    memset(in, 0, sizeof(*in));
    float mx = ((float)pad.lx - 128.0f) / 127.0f;
    float my = ((float)pad.ly - 128.0f) / 127.0f;
    if (fabsf(mx) < 0.24f) mx = 0.0f;
    if (fabsf(my) < 0.24f) my = 0.0f;
    in->rx = ((float)pad.rx - 128.0f) / 127.0f;
    in->ry = ((float)pad.ry - 128.0f) / 127.0f;
    if (fabsf(in->rx) < 0.24f) in->rx = 0.0f;
    if (fabsf(in->ry) < 0.24f) in->ry = 0.0f;

    /* Keep the physical D-pad edges separate as well as merging them into the
     * movement axes.  Menus use the explicit D-pad flags, so a digital press
     * works even if the analog stick is resting inside its dead zone. */
    in->dpad_left  = held(b, SCE_CTRL_LEFT);
    in->dpad_right = held(b, SCE_CTRL_RIGHT);
    in->dpad_up    = held(b, SCE_CTRL_UP);
    in->dpad_down  = held(b, SCE_CTRL_DOWN);
    /* A digital D-pad press overrides the stick on that axis.  This keeps a
     * drifting/held stick from producing the opposite direction at the same
     * time, which previously made a D-pad press cancel itself in the title
     * menu (up and down both true). */
    in->left  = in->dpad_left || (!in->dpad_right && mx < -0.2f);
    in->right = in->dpad_right || (!in->dpad_left && mx > 0.2f);
    in->up    = in->dpad_up || (!in->dpad_down && my < -0.35f);
    in->down  = in->dpad_down || (!in->dpad_up && my > 0.35f);
    in->mx = (in->right ? 1.0f : 0.0f) - (in->left ? 1.0f : 0.0f);
    in->my = (in->down ? 1.0f : 0.0f) - (in->up ? 1.0f : 0.0f);

    /* Cross is both the jump button and the menu confirm button.  Keep one
     * physical edge in both fields so menus can test either name without a
     * held Cross producing a second confirm. */
    in->jump = held(b, SCE_CTRL_CROSS);
    in->jump_pressed = in->jump && !held(pb, SCE_CTRL_CROSS);
    in->submit = in->jump;
    in->submit_pressed = in->jump_pressed;
    {
        int lfire = held(b, SCE_CTRL_LTRIGGER) || held(b, SCE_CTRL_L1);
        int rfire = held(b, SCE_CTRL_RTRIGGER) || held(b, SCE_CTRL_R1);
        int plfire = held(pb, SCE_CTRL_LTRIGGER) || held(pb, SCE_CTRL_L1);
        int prfire = held(pb, SCE_CTRL_RTRIGGER) || held(pb, SCE_CTRL_R1);
        /* Left trigger is the close attack, so firing lives on the right
         * trigger only.  Keeping fire on both shoulders would make every
         * L1/L2 melee press also start a shot. */
        in->fire = rfire;
        in->fire_pressed = (rfire && !prfire) ? 1 : 0;
        in->attack = lfire;
        in->attack_pressed = (lfire && !plfire) ? 1 : 0;
    }
    in->menu_pressed = held(b, SCE_CTRL_START) && !held(pb, SCE_CTRL_START);
    in->back_pressed = held(b, SCE_CTRL_CIRCLE) && !held(pb, SCE_CTRL_CIRCLE);
    /* Square swaps the gallery viewer between x1 and x2 and opens the
     * gallery from Stage Select.  L1/L2 remains the close attack. */
    in->square_pressed =
        held(b, SCE_CTRL_SQUARE) && !held(pb, SCE_CTRL_SQUARE);
    /* Triangle is the gallery's Play All shortcut; it is not used in play. */
    in->triangle_pressed =
        held(b, SCE_CTRL_TRIANGLE) && !held(pb, SCE_CTRL_TRIANGLE);
    in->shoulder_l_pressed =
        (held(b, SCE_CTRL_LTRIGGER) || held(b, SCE_CTRL_L1)) &&
        !(held(pb, SCE_CTRL_LTRIGGER) || held(pb, SCE_CTRL_L1));
    in->shoulder_r_pressed =
        (held(b, SCE_CTRL_RTRIGGER) || held(b, SCE_CTRL_R1)) &&
        !(held(pb, SCE_CTRL_RTRIGGER) || held(pb, SCE_CTRL_R1));

    prev = pad;
    prev_valid = 1;
}
