#ifndef LILLY_AUDIO_H
#define LILLY_AUDIO_H

#include <stdint.h>

int  audio_init(void);
void audio_shutdown(void);
void audio_play_frame(uint8_t control0, uint8_t frequency0, uint8_t volume0,
                      uint8_t control1, uint8_t frequency1, uint8_t volume1);

#endif
