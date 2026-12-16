/* gamepad.c
**
**    SDL2 GameController support for foobillard++
**
**    Controller input is translated into the same key actions the
**    keyboard produces, so every game mode keeps working unchanged.
**
**    Menu:   D-pad / left stick  navigate
**            A                   select          B / Start   back
**    Game:   left stick / D-pad  aim and tilt view (analog)
**            right stick X/Y     fine aim / shot strength
**            A                   shoot
**            B (hold)            english (spin) with stick / D-pad
**            X (hold)            move cue ball (ball in hand)
**            Y (hold)            raise / lower cue butt
**            L1 / R1             shot strength - / +
**            L2 / R2             zoom out / in
**            L3                  bird view        R3  cue view
**            Back                help             Start  menu
**            Back + Start        save settings and quit
**
**    Mappings come from SDL's built-in database, the
**    SDL_GAMECONTROLLERCONFIG environment variable (set by PortMaster),
**    the file named by FOO_GAMECONTROLLERDB and gamecontrollerdb.txt
**    in the data directory.
**
**    This program is free software; you can redistribute it and/or modify
**    it under the terms of the GNU General Public License Version 2 as
**    published by the Free Software Foundation;
*/

#include <stdio.h>
#include <stdlib.h>
#include <math.h>
#include "sys_stuff.h"
#include "billard3d.h"
#include "gamepad.h"

#define GP_MAX_PADS     4
#define GP_DEADZONE     0.18f
#define GP_MENU_DELAY   400   /* ms before menu navigation repeats */
#define GP_MENU_RATE    130   /* ms between menu repeats */
#define GP_AIM_MIN      3.0f   /* deg/s: slowest aim/tilt speed */
#define GP_AIM_MAX    120.0f   /* deg/s: full stick, or D-pad after GP_AIM_RAMP */
#define GP_AIM_RAMP  1500.0f   /* ms of D-pad hold to reach GP_AIM_MAX */

enum { DIR_UP, DIR_DOWN, DIR_LEFT, DIR_RIGHT, DIR_NUM };

static SDL_GameController *pads[GP_MAX_PADS];
static int gp_initialized = 0;

/* key that a button press emitted, so the release matches it */
static int held_key[SDL_CONTROLLER_BUTTON_MAX];
static int hold_controls = 0;      /* number of B/X/Y "mode" buttons held */
static int back_held = 0;

/* repeating directional input */
typedef struct {
    float mag;          /* 0..1 current strength */
    int   active;
    Uint32 next;        /* next fire time */
} RepeatState;

static RepeatState dir_state[DIR_NUM];
static RepeatState strength_state[2];   /* 0 = down, 1 = up */
static Uint32 aim_start[DIR_NUM];       /* when D-pad aiming began, 0 = not held */
static Uint32 last_update;              /* time of the previous gamepad_update */

static const int dir_key[DIR_NUM] = { KSYM_UP, KSYM_DOWN, KSYM_LEFT, KSYM_RIGHT };

static float axis_value(SDL_GameController *c, SDL_GameControllerAxis a)
{
    float v = SDL_GameControllerGetAxis(c, a) / 32767.0f;
    if (v > 1.0f) v = 1.0f;
    if (v < -1.0f) v = -1.0f;
    if (fabsf(v) < GP_DEADZONE) return 0.0f;
    /* rescale so the output starts at 0 just outside the dead zone */
    return (v > 0 ? v - GP_DEADZONE : v + GP_DEADZONE) / (1.0f - GP_DEADZONE);
}

static void open_pad(int device_index)
{
    int i;
    SDL_GameController *c;

    if (!SDL_IsGameController(device_index)) {
        fprintf(stderr, "Joystick %d (%s) has no controller mapping, ignored\n",
                device_index, SDL_JoystickNameForIndex(device_index));
        return;
    }
    c = SDL_GameControllerOpen(device_index);
    if (!c) return;
    for (i = 0; i < GP_MAX_PADS; i++) {
        if (pads[i] == c) return;           /* already open */
    }
    for (i = 0; i < GP_MAX_PADS; i++) {
        if (!pads[i]) {
            pads[i] = c;
            fprintf(stderr, "Gamepad connected: %s\n", SDL_GameControllerName(c));
            return;
        }
    }
    SDL_GameControllerClose(c);
}

static void close_pad(SDL_JoystickID id)
{
    int i;
    for (i = 0; i < GP_MAX_PADS; i++) {
        if (pads[i] &&
            SDL_JoystickInstanceID(SDL_GameControllerGetJoystick(pads[i])) == id) {
            SDL_GameControllerClose(pads[i]);
            pads[i] = NULL;
        }
    }
}

void gamepad_init(void)
{
    const char *db;
    char path[1024];
    int i;

    if (SDL_InitSubSystem(SDL_INIT_GAMECONTROLLER) < 0) {
        fprintf(stderr, "Gamepad support unavailable: %s\n", SDL_GetError());
        return;
    }
    gp_initialized = 1;

    db = getenv("FOO_GAMECONTROLLERDB");
    if (db && *db) {
        if (SDL_GameControllerAddMappingsFromFile(db) < 0) {
            fprintf(stderr, "Could not read %s: %s\n", db, SDL_GetError());
        }
    }
    snprintf(path, sizeof(path), "%s/gamecontrollerdb.txt", get_data_dir());
    SDL_GameControllerAddMappingsFromFile(path);   /* optional */

    for (i = 0; i < SDL_NumJoysticks(); i++) {
        open_pad(i);
    }
    SDL_GameControllerEventState(SDL_ENABLE);
}

/***********************************************************************
 *                          button handling                            *
 ***********************************************************************/

static int button_key(SDL_GameControllerButton b, int in_menu)
{
    if (in_menu) {
        switch (b) {
        case SDL_CONTROLLER_BUTTON_A:     return 13;
        case SDL_CONTROLLER_BUTTON_B:
        case SDL_CONTROLLER_BUTTON_START: return 27;
        default:                          return 0;
        }
    }
    switch (b) {
    case SDL_CONTROLLER_BUTTON_A:             return ' ';
    case SDL_CONTROLLER_BUTTON_B:             return 'e';
    case SDL_CONTROLLER_BUTTON_X:             return 'm';
    case SDL_CONTROLLER_BUTTON_Y:             return 'b';
    case SDL_CONTROLLER_BUTTON_START:         return 27;
    case SDL_CONTROLLER_BUTTON_BACK:          return KSYM_F1;
    case SDL_CONTROLLER_BUTTON_LEFTSTICK:     return KSYM_F2;
    case SDL_CONTROLLER_BUTTON_RIGHTSTICK:    return KSYM_F3;
    default:                                  return 0;
    }
}

static int is_hold_control(int key)
{
    return key == 'e' || key == 'm' || key == 'b';
}

static void button_down(SDL_GameControllerButton b)
{
    int key;

    if (b < 0 || b >= SDL_CONTROLLER_BUTTON_MAX) return;

    if (b == SDL_CONTROLLER_BUTTON_BACK) back_held = 1;
    if (b == SDL_CONTROLLER_BUTTON_START && back_held) {
        save_config();
        sys_exit(0);
    }

    /* D-pad and shoulders are polled as repeating inputs */
    switch (b) {
    case SDL_CONTROLLER_BUTTON_DPAD_UP:
    case SDL_CONTROLLER_BUTTON_DPAD_DOWN:
    case SDL_CONTROLLER_BUTTON_DPAD_LEFT:
    case SDL_CONTROLLER_BUTTON_DPAD_RIGHT:
    case SDL_CONTROLLER_BUTTON_LEFTSHOULDER:
    case SDL_CONTROLLER_BUTTON_RIGHTSHOULDER:
        return;
    default:
        break;
    }

    key = button_key(b, game_menu_active());
    if (!key) return;
    if (b == SDL_CONTROLLER_BUTTON_BACK) {
        /* help is toggled on release so Back+Start does not flash it */
        held_key[b] = key;
        return;
    }
    held_key[b] = key;
    if (is_hold_control(key)) hold_controls++;
    Key(key, 0);
}

static void button_up(SDL_GameControllerButton b)
{
    int key;

    if (b < 0 || b >= SDL_CONTROLLER_BUTTON_MAX) return;
    if (b == SDL_CONTROLLER_BUTTON_BACK) {
        back_held = 0;
        if (held_key[b] && !game_menu_active()) Key(held_key[b], 0);
        held_key[b] = 0;
        return;
    }
    key = held_key[b];
    held_key[b] = 0;
    if (!key) return;
    if (is_hold_control(key) && hold_controls > 0) hold_controls--;
    KeyUp(key);
}

void gamepad_handle_event(const SDL_Event *e)
{
    if (!gp_initialized) return;

    switch (e->type) {
    case SDL_CONTROLLERDEVICEADDED:
        open_pad(e->cdevice.which);
        break;
    case SDL_CONTROLLERDEVICEREMOVED:
        close_pad(e->cdevice.which);
        break;
    case SDL_CONTROLLERBUTTONDOWN:
        button_down((SDL_GameControllerButton)e->cbutton.button);
        break;
    case SDL_CONTROLLERBUTTONUP:
        button_up((SDL_GameControllerButton)e->cbutton.button);
        break;
    default:
        break;
    }
}

/***********************************************************************
 *                     per-frame analog handling                       *
 ***********************************************************************/

/* fire a repeating input; returns 1 when the key should be sent now */
static int repeat_due(RepeatState *s, float mag, Uint32 now,
                      Uint32 delay, Uint32 interval)
{
    if (mag <= 0.0f) {
        s->active = 0;
        s->mag = 0.0f;
        return 0;
    }
    s->mag = mag;
    if (!s->active) {
        s->active = 1;
        s->next = now + delay;
        return 1;
    }
    if ((Sint32)(now - s->next) >= 0) {
        s->next = now + interval;
        return 1;
    }
    return 0;
}

void gamepad_update(void)
{
    float dir[DIR_NUM] = { 0, 0, 0, 0 };
    float fine_x = 0.0f, strength = 0.0f, zoom = 0.0f;
    int dpad[DIR_NUM] = { 0, 0, 0, 0 };
    int shoulder_dn = 0, shoulder_up = 0;
    int i, any = 0, in_menu;
    Uint32 now, dt;

    if (!gp_initialized) return;

    for (i = 0; i < GP_MAX_PADS; i++) {
        SDL_GameController *c = pads[i];
        float lx, ly, rx, ry, lt, rt;
        if (!c) continue;
        any = 1;
        lx = axis_value(c, SDL_CONTROLLER_AXIS_LEFTX);
        ly = axis_value(c, SDL_CONTROLLER_AXIS_LEFTY);
        rx = axis_value(c, SDL_CONTROLLER_AXIS_RIGHTX);
        ry = axis_value(c, SDL_CONTROLLER_AXIS_RIGHTY);
        lt = axis_value(c, SDL_CONTROLLER_AXIS_TRIGGERLEFT);
        rt = axis_value(c, SDL_CONTROLLER_AXIS_TRIGGERRIGHT);

        if (ly < 0 && -ly > dir[DIR_UP])    dir[DIR_UP]    = -ly;
        if (ly > 0 &&  ly > dir[DIR_DOWN])  dir[DIR_DOWN]  =  ly;
        if (lx < 0 && -lx > dir[DIR_LEFT])  dir[DIR_LEFT]  = -lx;
        if (lx > 0 &&  lx > dir[DIR_RIGHT]) dir[DIR_RIGHT] =  lx;
        if (fabsf(rx) > fabsf(fine_x)) fine_x = rx;
        if (fabsf(ry) > fabsf(strength)) strength = -ry;
        zoom += rt - lt;

        dpad[DIR_UP]    |= SDL_GameControllerGetButton(c, SDL_CONTROLLER_BUTTON_DPAD_UP);
        dpad[DIR_DOWN]  |= SDL_GameControllerGetButton(c, SDL_CONTROLLER_BUTTON_DPAD_DOWN);
        dpad[DIR_LEFT]  |= SDL_GameControllerGetButton(c, SDL_CONTROLLER_BUTTON_DPAD_LEFT);
        dpad[DIR_RIGHT] |= SDL_GameControllerGetButton(c, SDL_CONTROLLER_BUTTON_DPAD_RIGHT);
        shoulder_dn |= SDL_GameControllerGetButton(c, SDL_CONTROLLER_BUTTON_LEFTSHOULDER);
        shoulder_up |= SDL_GameControllerGetButton(c, SDL_CONTROLLER_BUTTON_RIGHTSHOULDER);
    }
    if (!any) return;

    now = SDL_GetTicks();
    dt = last_update ? now - last_update : 0;
    if (dt > 100) dt = 100;                  /* no jump after a stall */
    last_update = now;
    in_menu = game_menu_active();

    if (in_menu) {
        for (i = 0; i < DIR_NUM; i++) {
            float m = dpad[i] ? 1.0f : (dir[i] > 0.5f ? 1.0f : 0.0f);
            if (i == DIR_LEFT || i == DIR_RIGHT) m = 0.0f;   /* menus are vertical */
            if (repeat_due(&dir_state[i], m, now, GP_MENU_DELAY, GP_MENU_RATE)) {
                Key(dir_key[i], 0);
            }
        }
        strength_state[0].active = strength_state[1].active = 0;
        return;
    }

    /* right stick X adds a slow fine-aim component */
    if (fine_x < 0 && dir[DIR_LEFT] < 0.25f * -fine_x)  dir[DIR_LEFT]  = 0.25f * -fine_x;
    if (fine_x > 0 && dir[DIR_RIGHT] < 0.25f * fine_x)  dir[DIR_RIGHT] = 0.25f * fine_x;

    for (i = 0; i < DIR_NUM; i++) {
        float m = dir[i];
        Uint32 interval;
        if (!dpad[i]) aim_start[i] = 0;
        if (hold_controls) {
            /* english / ball-in-hand / cue butt move in fixed steps:
               analog value controls the repeat rate */
            if (dpad[i] && m < 0.2f) m = 0.2f;   /* D-pad = slow precise moves */
            interval = (Uint32)(150.0f - 135.0f * m);
            if (repeat_due(&dir_state[i], m, now, interval, interval)) {
                Key(dir_key[i], 0);
                KeyUp(0);
            }
        } else if (m > 0.0f || dpad[i]) {
            /* view rotation in deg/s, so the speed does not depend on the frame rate:
               the stick sets it by deflection, the D-pad starts slow for precise
               aiming and speeds up while held */
            float r = m * m;
            if (dpad[i]) {
                float t;
                if (!aim_start[i]) aim_start[i] = now;
                t = (now - aim_start[i]) / GP_AIM_RAMP;
                if (t > 1.0f) t = 1.0f;
                if (t * t > r) r = t * t;
            }
            dir_state[i].active = 1;
            game_set_key_step((GP_AIM_MIN + (GP_AIM_MAX - GP_AIM_MIN) * r) * dt / 1000.0);
            Key(dir_key[i], 0);
        } else if (dir_state[i].active) {
            dir_state[i].active = 0;
            KeyUp(0);                         /* reset key acceleration */
        }
    }

    /* shot strength: shoulders step, right stick Y analog */
    {
        float up = shoulder_up ? 0.5f : (strength > 0 ? strength : 0.0f);
        float dn = shoulder_dn ? 0.5f : (strength < 0 ? -strength : 0.0f);
        Uint32 iu = (Uint32)(120.0f - 110.0f * up);
        Uint32 id = (Uint32)(120.0f - 110.0f * dn);
        if (repeat_due(&strength_state[1], up, now, 250, iu)) Key(KSYM_PAGE_UP, 0);
        if (repeat_due(&strength_state[0], dn, now, 250, id)) Key(KSYM_PAGE_DOWN, 0);
    }

    /* zoom: analog triggers */
    if (zoom != 0.0f) {
        int d = (int)lrintf(-zoom * 4.0f);
        if (d) zoom_in_out(d);
    }
}
