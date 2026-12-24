#ifndef LILLY_GAME_H
#define LILLY_GAME_H

#include <stdint.h>

#define FRAMEBUFFER_WIDTH 160
#define FRAMEBUFFER_HEIGHT 270

/* Lilly state flags stored in lilly_flags. */
#define LILLY_FLAG_DEAD 0x80
#define LILLY_FLAG_JUMPING 0x40
#define LILLY_FLAG_FIRE_HELD 0x20

typedef struct {
    int left, right, up, fire, reset, difficulty_toggle;
} Input;

typedef struct {
    /* Displayed progress values and scene palette. */
    uint8_t lives;                /* BCD lives */
    uint8_t effect_timer;         /* jump/death sound timer */
    uint8_t scene_number;         /* BCD scene number on screen */
    uint8_t scene_type;           /* scene_counter & 3 */
    uint8_t scene_counter;        /* completed-scene progression */
    uint8_t countdown_high_bcd;   /* leading countdown digits (always 0) */
    uint8_t countdown_mid_bcd;    /* countdown thousands and hundreds */
    uint8_t countdown_low_bcd;    /* countdown tens and units */
    uint8_t score_high_bcd;       /* score hundred-thousands and ten-thousands */
    uint8_t score_mid_bcd;        /* score thousands and hundreds */
    uint8_t score_low_bcd;        /* score tens and units */
    uint8_t palette[14];          /* scene colours 0..13 */

    /* Lilly. */
    uint8_t lilly_x;              /* Lilly x, 8..0x9F */
    uint8_t lilly_y_offset;       /* y = 112 + lilly_y_offset */
    uint8_t lilly_reflect;        /* REFP0 value: 0 = right, 8 = left */
    uint8_t lilly_flags;          /* LILLY_FLAG_* */
    uint8_t jump_counter;         /* jump phase counter */

    /* Enemies. */
    uint8_t hawk_x_slot0, hawk_x_slot1;
    uint8_t hawk_y_slot0, hawk_y_slot1;
    uint8_t hawk_path_slot0, hawk_path_slot1;
    uint8_t croc_x;               /* croc base x, wraps 0x9F -> 0 */
    uint8_t animal_base_x;        /* animal base x */

    /* Scene timing, palette seed, and animated terrain. */
    uint8_t frame_counter;
    uint8_t scene_start_frame;    /* frame_counter snapshot at scene start */
    uint8_t terrain_anim_seed;    /* inverted scene_start_frame */
    uint8_t terrain_anim_index1;  /* animated terrain index for PF1 */
    uint8_t terrain_anim_index2;  /* animated terrain index for PF2 */
    uint8_t palette_seed;         /* frame_counter snapshot used for palette */
    uint8_t special_palette_index;/* 0..19, also selects music pattern & 3 */

    /* Music and sound engine state. */
    uint8_t music_timer;          /* decrements at each pattern end */
    uint8_t music_pattern;        /* current music pattern 0..4 */
    uint8_t melody_note_timer;
    uint8_t bass_note_timer;
    uint8_t melody_step;          /* current melody step in pattern */
    uint8_t bass_fade_index;      /* bass note/fade table index */
    uint8_t melody_envelope;      /* melody volume, 0..15 */
    uint8_t bass_envelope;        /* bass volume, 0..15 */
    uint8_t bass_transpose;       /* marker low nibble for bass transpose */
    uint8_t melody_timbre;        /* AUDC0 control value */
    uint8_t melody_decay_mask;    /* melody envelope decay mask */
    uint8_t bass_decay_mask;      /* bass envelope decay mask */
    uint8_t audio_control[2];     /* AUDC0, AUDC1 */
    uint8_t audio_frequency[2];   /* AUDF0, AUDF1 */
    uint8_t audio_volume[2];      /* AUDV0, AUDV1 */
    uint8_t effect_is_death;      /* effect_timer is a death tone, not jump */

    /* Overall game state. */
    uint32_t score_total;
    uint8_t difficulty_a;         /* 1 = difficulty A (lose life on death) */
    uint8_t title;
    uint8_t game_over;
    int facing_direction;         /* 1 right, -1 left */
    uint64_t total_frames;

    /* Derived runtime values. */
    int jumping;
    int lilly_moving;
    int fast_jump_steps;
    int ground_y_offset;
    int standing_on_croc;
    int lilly_grounded;
    int animal_copy_x[3];
    int animal_visible;
    int animal_copies;
    int animal_frame;
    int croc_copy_x[3];
    int croc_frame;
} Game;

void game_init(Game *game);
void game_new(Game *game);
void game_tick(Game *game, Input input);
int  terrain_is_solid(const Game *game, int x, int y);
int  terrain_band_pf1(const Game *game, int band);
int  terrain_band_pf2(const Game *game, int band);

#endif
