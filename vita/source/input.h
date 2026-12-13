#ifndef UDONGE_INPUT_H
#define UDONGE_INPUT_H

typedef struct {
    float mx, my;
    int jump, jump_pressed;      /* Cross: jump and menu confirm */
    int fire;                    /* R1 / R2: shoot */
    int fire_pressed;
    int attack, attack_pressed;  /* L1 / L2: close attack */
    int submit;                  /* Cross: menu confirm */
    int submit_pressed;
    int square_pressed;          /* Square: gallery x1/x2 swap */
    int triangle_pressed;        /* Triangle: gallery Play All toggle */
    int menu_pressed;            /* Start  */
    int back_pressed;            /* Circle: cancel / back */
    int shoulder_l_pressed;      /* L1 / L2 */
    int shoulder_r_pressed;      /* R1 / R2 */
    int up, down, left, right;
    int dpad_up, dpad_down, dpad_left, dpad_right;
    float rx, ry;                /* right stick, for gallery scroll */
} Input;

void input_init(void);
void input_poll(Input *in);

#endif
