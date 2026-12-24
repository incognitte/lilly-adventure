#ifndef LILLY_RENDER_H
#define LILLY_RENDER_H

#include "game.h"

int  render_init(void);
void render_shutdown(void);
void render_frame(const Game *game, uint8_t framebuffer[FRAMEBUFFER_HEIGHT][FRAMEBUFFER_WIDTH]);
void render_present(const uint8_t framebuffer[FRAMEBUFFER_HEIGHT][FRAMEBUFFER_WIDTH]);

#endif
