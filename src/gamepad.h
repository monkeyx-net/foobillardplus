/* gamepad.h
**
**    SDL2 GameController support for foobillard++
**
**    This program is free software; you can redistribute it and/or modify
**    it under the terms of the GNU General Public License Version 2 as
**    published by the Free Software Foundation;
*/

#ifndef GAMEPAD_H
#define GAMEPAD_H

#include <SDL2/SDL.h>

/* called from sys_stuff.c */
void gamepad_init(void);
void gamepad_handle_event(const SDL_Event *e);
void gamepad_update(void);

/* hooks provided by billard3d.c */
int  game_menu_active(void);
void game_set_key_step(double s);
void zoom_in_out(int direction);

#endif /* GAMEPAD_H */
