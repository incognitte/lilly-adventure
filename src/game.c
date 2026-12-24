/* Lilly Adventure game logic ported from Atari 2600 ROM (0xF000..0xFFFF). */
#include "game.h"
#include "data.h"
#include "tia_palette.h"
#include "defs.h"
#include <string.h>
#include <stdlib.h>

#define PLAYFIELD_TOP 166
#define PLAYFIELD_ROWS 31     /* bands 0..4 (4 rows each) + band 4 repeat */
#define STATUS_TOP 197
#define LILLY_BASE_Y 112
#define LILLY_WIDTH 8
#define LILLY_HEIGHT 16
#define CROC_Y 188
#define ANIMAL_Y 154
#define GROUND_Y_CALIBRATION 126     /* lilly_y_offset = terrain_top_y - 126 (ROM ground BD=0x28) */

static uint8_t bcd_increment(uint8_t value)
{
    if ((value & LOW_NIBBLE_MASK) == 9)
        return (uint8_t)((value & HIGH_NIBBLE_MASK) + BCD_CARRY);
    return (uint8_t)(value + 1);
}

static uint8_t bcd_decrement(uint8_t value)
{
    if ((value & LOW_NIBBLE_MASK) == 0)
        value = (uint8_t)(value - BCD_CARRY);
    return (uint8_t)(value - 1);
}

static uint32_t countdown_value(const Game *game)
{
    return (uint32_t)(game->countdown_mid_bcd >> 4) * 1000u +
           (uint32_t)(game->countdown_mid_bcd & LOW_NIBBLE_MASK) * 100u +
           (uint32_t)(game->countdown_low_bcd >> 4) * 10u +
           (uint32_t)(game->countdown_low_bcd & LOW_NIBBLE_MASK);
}

static void countdown_decrement(Game *game)
{
    int value = (int)countdown_value(game);
    if (value > 0) value--;
    game->countdown_mid_bcd = (uint8_t)(((value / 1000) << 4) | ((value / 100) % 10));
    game->countdown_low_bcd = (uint8_t)((((value / 10) % 10) << 4) | (value % 10));
}

static void countdown_reset(Game *game)
{
    game->countdown_mid_bcd = COUNTDOWN_START_MID;
    game->countdown_low_bcd = 0;
}

/* ---- terrain access ---------------------------------------------------- */

int terrain_band_pf1(const Game *game, int band)
{
    if (band < 0 || band > 4) return 0;
    if (game->scene_type == 2) {
        int anim_index = game->terrain_anim_index1 & 7;
        const uint8_t *terrain_row =
            (game->scene_start_frame & TERRAIN_ANIM_PF1_VARIANT_BIT)
            ? TERRAIN_ANIM_B[anim_index] : TERRAIN_ANIM_A[anim_index];
        return terrain_row[band];
    }
    return TERRAIN_SEASONS[(game->scene_counter >> 2) & TERRAIN_SEASON_MASK][band];
}

int terrain_band_pf2(const Game *game, int band)
{
    if (band < 0 || band > 4) return 0;
    if (game->scene_type == 2) {
        int anim_index = game->terrain_anim_index2 & 7;
        const uint8_t *terrain_row =
            (game->scene_start_frame & TERRAIN_ANIM_PF2_VARIANT_BIT)
            ? TERRAIN_ANIM_B[anim_index] : TERRAIN_ANIM_A[anim_index];
        return terrain_row[band];
    }
    return TERRAIN_SEASONS[(game->scene_counter >> 2) & TERRAIN_SEASON_MASK][band];
}

/* Return 1 if pixel (x,y) is solid terrainput. Playfield reflects (CTRLPF=0x31). */
int terrain_is_solid(const Game *game, int x, int y)
{
    int band, mirrored_x, pixel_set;
    int playfield0, playfield1, playfield2;
    if (x < 0 || x >= FRAMEBUFFER_WIDTH) return 0;
    if (y < PLAYFIELD_TOP || y >= PLAYFIELD_TOP + PLAYFIELD_ROWS) return 0;
    band = (y - PLAYFIELD_TOP) / 4;
    if (band > 4) band = 4;
    mirrored_x = x;
    if (mirrored_x >= 80) mirrored_x = 159 - mirrored_x;
    playfield0 = PF0_SOLID_LEFT;
    playfield1 = terrain_band_pf1(game, band);
    playfield2 = terrain_band_pf2(game, band);
    if (mirrored_x < 16) {
        pixel_set = (playfield0 >> (4 + mirrored_x / 4)) & 1;
    } else if (mirrored_x < 48) {
        pixel_set = (playfield1 >> (7 - (mirrored_x - 16) / 4)) & 1;
    } else if (mirrored_x < 80) {
        pixel_set = (playfield2 >> ((mirrored_x - 48) / 4)) & 1;
    } else {
        pixel_set = 0;
    }
    return pixel_set;
}

/* Topmost solid terrain row at column x, or -1 if none. */
static int terrain_surface_y(const Game *game, int x)
{
    int screen_y;
    for (screen_y = PLAYFIELD_TOP; screen_y < PLAYFIELD_TOP + PLAYFIELD_ROWS; screen_y++)
        if (terrain_is_solid(game, x, screen_y)) return screen_y;
    return -1;
}

static int lilly_overlaps_terrain(const Game *game, int left_x, int y_offset)
{
    int pixel_x, pixel_y;
    int top_y = LILLY_BASE_Y + y_offset;
    /* Check torso/legs only; feet touching ground is normal standing. */
    for (pixel_x = left_x; pixel_x < left_x + LILLY_WIDTH; pixel_x++) {
        for (pixel_y = top_y + 4; pixel_y <= top_y + LILLY_HEIGHT - 5; pixel_y++) {
            if (terrain_is_solid(game, pixel_x, pixel_y)) return 1;
        }
    }
    return 0;
}

/* Surface Y offset under any column of Lilly, or 0 if there is no terrain. */
static int terrain_support_offset(const Game *game, int left_x, int *surface_offset)
{
    for (int pixel_offset = 0; pixel_offset < LILLY_WIDTH; pixel_offset++) {
        int surface_y = terrain_surface_y(game, left_x + pixel_offset);
        if (surface_y >= 0) {
            *surface_offset = surface_y - GROUND_Y_CALIBRATION;
            return 1;
        }
    }
    return 0;
}

/* ---- scene setup ------------------------------------------------------- */

static void setup_palette(Game *game)
{
    uint8_t primary_color, secondary_color;
    if ((game->scene_counter & 3) == 3) {
        int palette_index = game->special_palette_index % 20;
        memcpy(game->palette, SPECIAL_PALETTES[palette_index], 14);
        game->special_palette_index = (uint8_t)((game->special_palette_index + 1) % 20);
        return;
    }
    primary_color = PALETTE_PRIMARY_COLORS[game->scene_counter & 1];
    secondary_color = PALETTE_SECONDARY_COLORS[(game->scene_counter >> 1) & 3];
    game->palette[0] = primary_color; game->palette[1] = primary_color;
    game->palette[2] = primary_color; game->palette[6] = primary_color;
    game->palette[4] = secondary_color; game->palette[5] = secondary_color;
    game->palette[7] = secondary_color;
    /* palette[3] is not reset by the ROM; it persists from the last special block. */
    game->palette[8] = PALETTE_SEED_COLORS[game->palette_seed & 3];
    game->palette[9] = game->palette[8];
    game->palette[10] = game->palette[8];
    game->palette[11] = PALETTE_SEED_COLORS[(game->palette_seed >> 2) & 3];
    game->palette[12] = PALETTE_SEED_COLORS[(game->palette_seed >> 4) & 3];
    game->palette[13] = PALETTE_SEED_COLORS[(game->palette_seed >> 6) & 3];
}

/* F99D: start a music pattern (music_pattern, melody_step, melody_note_timer). */
static void music_start(Game *game, uint8_t pattern)
{
    game->music_pattern = pattern;
    game->melody_step = 0;
    game->melody_note_timer = 0;
}

/* F9A6: clamp animated terrain index so (index & 7) stays in 0..6. */
static uint8_t normalize_terrain_anim_index(uint8_t value)
{
    int low = value & 7;
    if (low == 0) return (uint8_t)(value + 1);
    if (low >= 7) return (uint8_t)(value - 1);
    return value;
}

static void setup_scene(Game *game)
{
    /* F8D6: snapshot frame counter; inverted scene_start_frame selects enemy variants. */
    game->scene_start_frame = game->frame_counter;
    game->palette_seed = game->frame_counter;
    game->terrain_anim_seed = (uint8_t)~game->scene_start_frame;
    game->scene_type = (uint8_t)(game->scene_counter & 3);
    setup_palette(game);

    /* F93A..F948: special scenes play pattern 4; every fourth scene starts
       pattern special_palette_index & 3. Other scene changes keep the current tune. */
    if ((game->scene_counter & SPECIAL_SCENE_MASK) == SPECIAL_SCENE_MASK)
        music_start(game, 4);
    else if ((game->scene_counter & 3) == 0)
        music_start(game, (uint8_t)(game->special_palette_index & 3));

    /* Animated terrain init for scene_type == 2 (F8E0..F8F1). */
    game->terrain_anim_index1 =
        normalize_terrain_anim_index((uint8_t)(game->terrain_anim_seed & LOW_NIBBLE_MASK));
    game->terrain_anim_index2 = normalize_terrain_anim_index((uint8_t)(game->terrain_anim_seed >> 4));
    if (game->scene_type & 1) game->animal_base_x = ANIMAL_ODD_START_X;

    /* ROM setup_scene does not clear jump/fire flags; a scene change keeps
       the current Lilly physics state. */
    game->fast_jump_steps = 0;
    game->standing_on_croc = 0;
}

void game_init(Game *game)
{
    memset(game, 0, sizeof(*game));
    game->title = 1;
    game->difficulty_a = 0; /* ROM switch B default */
    game->lives = 0;
    game->frame_counter = 0;
    game->scene_start_frame = 0;
    game->terrain_anim_seed = BYTE_MASK;
    game->palette_seed = 0;
    game->special_palette_index = 0;
    game->lilly_x = 8;
    game->lilly_y_offset = LILLY_GROUND_Y;
    game->countdown_mid_bcd = COUNTDOWN_START_MID;
    game->countdown_low_bcd = 0;
    game->hawk_x_slot0 = HAWK_START_X;  /* FA89 power-on init */
    game->hawk_y_slot0 = HAWK_START_Y;
    game->hawk_x_slot1 = 0;
    game->hawk_y_slot1 = 0;
    game->croc_x = CROC_START_X;
    game->animal_base_x = ANIMAL_CENTER_X;
    game->hawk_path_slot0 = 0;
    game->hawk_path_slot1 = 0;
    game->facing_direction = 1;
    game->lilly_reflect = 0;
    setup_scene(game);
    game->lilly_grounded = 1;
    game->title = 1;
}

void game_new(Game *game)
{
    uint8_t preserved_difficulty = game->difficulty_a;
    uint8_t preserved_frame = game->frame_counter;
    uint8_t preserved_croc_x = game->croc_x;
    uint8_t preserved_animal_x = game->animal_base_x;
    uint8_t preserved_hawk_x0 = game->hawk_x_slot0;
    uint8_t preserved_hawk_x1 = game->hawk_x_slot1;
    uint8_t preserved_hawk_y0 = game->hawk_y_slot0;
    uint8_t preserved_hawk_y1 = game->hawk_y_slot1;
    uint8_t preserved_palette_slot3 = game->palette[3];
    memset(game, 0, sizeof(*game));
    game->difficulty_a = preserved_difficulty;
    game->title = 0;
    game->game_over = 0;

    /* FAB7: new game state. frame_counter and sprite positions are kept from title. */
    game->frame_counter = preserved_frame;
    game->croc_x = preserved_croc_x;
    game->animal_base_x = preserved_animal_x;
    game->hawk_x_slot0 = preserved_hawk_x0;
    game->hawk_x_slot1 = preserved_hawk_x1;
    game->hawk_y_slot0 = preserved_hawk_y0;
    game->hawk_y_slot1 = preserved_hawk_y1;
    game->palette[3] = preserved_palette_slot3;
    game->lives = START_LIVES;           /* lives (BCD) */
    game->effect_timer = 0;
    game->scene_number = 0;           /* scene number (BCD) */
    game->scene_counter = 0;           /* season/level progression */
    game->scene_type = 0;
    game->melody_note_timer = 0;
    game->bass_note_timer = 0;
    game->special_palette_index = 0;
    game->palette_seed = 0;
    game->hawk_path_slot0 = 0;
    game->hawk_path_slot1 = 0;
    game->score_total = 0;
    game->score_high_bcd = game->score_mid_bcd = game->score_low_bcd = 0;
    game->countdown_high_bcd = 0;
    countdown_reset(game);
    game->lilly_x = 8;
    game->lilly_y_offset = LILLY_START_Y;      /* FAB7 starts at 0x24; gravity settles */
    game->facing_direction = 1;
    game->lilly_reflect = 0;
    setup_scene(game);
    game->lilly_y_offset = LILLY_START_Y;
    game->lilly_flags = 0;
    game->jump_counter = 0;
    game->jumping = 0;
    game->lilly_moving = 0;
    game->lilly_grounded = 0;
    game->standing_on_croc = 0;
    game->effect_is_death = 0;
}

/* ---- collision / death ------------------------------------------------- */

static void add_score(Game *game, uint32_t points)
{
    game->score_total += points;
    game->score_high_bcd = (uint8_t)(((game->score_total / 100000) % 10 << 4) |
                      ((game->score_total / 10000) % 10));
    game->score_mid_bcd = (uint8_t)(((game->score_total / 1000) % 10 << 4) |
                      ((game->score_total / 100) % 10));
    game->score_low_bcd = (uint8_t)(((game->score_total / 10) % 10 << 4) |
                      (game->score_total % 10));
}

/* F446/F44A: mark Lilly dead and start D2 death timer; respawn F45D waits until
   the timer expires while supported, or until Lilly falls below 0x80. */
static void kill_lilly(Game *game)
{
    if (game->lilly_flags & LILLY_FLAG_DEAD) return;
    if (game->game_over) return;
    game->effect_timer = DEATH_TIMER_START;
    game->effect_is_death = 1;
    game->lilly_flags |= LILLY_FLAG_DEAD;
    game->lilly_grounded = 0;
}

/* F45D: respawn at home, difficulty A loses one life (last life enters
   game-over), countdown resets when a life remains, odd scene resets animal x. */
static void respawn_lilly(Game *game)
{
    game->lilly_y_offset = LILLY_GROUND_Y;
    game->lilly_x = 8;
    game->lilly_flags &= (uint8_t)~(LILLY_FLAG_DEAD | LILLY_FLAG_JUMPING);
    game->jumping = 0;
    game->fast_jump_steps = 0;
    game->standing_on_croc = 0;
    game->lilly_grounded = 1;
    game->lilly_moving = 0;
    game->effect_is_death = 0;
    if (game->difficulty_a && game->lives > 0)
        game->lives = bcd_decrement(game->lives);
    if (game->lives == 0) {
        game->game_over = 1;
        if (game->scene_type & 1) game->animal_base_x = ANIMAL_ODD_START_X;
        return;
    }
    countdown_reset(game);
    if (game->scene_type & 1) game->animal_base_x = ANIMAL_ODD_START_X;
}

static void update_enemies(Game *game)
{
    /* ---- hawk path / positions (F62B..F68F) ---- */
    if ((game->frame_counter & HAWK_PATH_UPDATE_MASK) == 0) {
        game->hawk_path_slot1 =
            (uint8_t)((game->hawk_path_slot1 + 1) & LOW_NIBBLE_MASK);
        if (game->hawk_path_slot0 < 3)
            game->hawk_path_slot0 =
                (uint8_t)(game->hawk_path_slot0 + HAWK_PATH_STEP);
        else game->hawk_path_slot0 = (uint8_t)(game->hawk_path_slot0 - 3);
    }
    if (game->frame_counter & 1) {
        int hawk_slot = (game->frame_counter >> 1) & 1;
        uint8_t *hawk_x_ptr = hawk_slot ? &game->hawk_x_slot1 : &game->hawk_x_slot0;
        uint8_t *hawk_y_ptr = hawk_slot ? &game->hawk_y_slot1 : &game->hawk_y_slot0;
        int hawk_path_index = hawk_slot ? game->hawk_path_slot1 : game->hawk_path_slot0;
        uint8_t target_value = HAWK_PATH[hawk_path_index];
        int current_value = *hawk_x_ptr;
        if (current_value < target_value) {
            if (current_value < HAWK_X_MAX) current_value++;
        } else {
            if (current_value >= 8) current_value--;
        }
        *hawk_x_ptr = (uint8_t)current_value;
        current_value = *hawk_y_ptr;
        target_value &= HAWK_Y_MASK;
        if (current_value < target_value) {
            if (current_value < HAWK_Y_BOUNDS_MAX[hawk_slot]) current_value++;
        } else {
            if (current_value >= HAWK_Y_BOUNDS_MIN[hawk_slot]) current_value--;
        }
        *hawk_y_ptr = (uint8_t)current_value;
    }

    /* ---- animal (F5AB..F62A) ---- */
    {
        int animal_variant = (game->scene_start_frame >> 2) & 3;
        game->animal_frame =
            ((game->scene_start_frame & SCENE_SNAP_ANIMAL_FRAME_BIT) ? 0 : 2) +
            ((game->frame_counter >> 4) & 1);
        if (game->scene_type & 1) {
            game->animal_visible = 1;
            game->animal_copies = (game->scene_type == 3) ? 3 : 2;
            if ((game->frame_counter & FRAME_EVERY_4_MASK) == 0) {
                if (game->animal_base_x == 0) game->animal_base_x = MAX_X;
                else game->animal_base_x--;
            }
        } else {
            game->animal_copies = 1;
            if (animal_variant < 2) {
                game->animal_base_x = ANIMAL_CENTER_X;
                game->animal_visible =
                    (game->scene_start_frame & SCENE_SNAP_ANIMAL_VISIBLE_BIT) ? 1 : 0;
            } else if (animal_variant == 2) {
                game->animal_visible = 0;
            } else {
                game->animal_base_x =
                    (game->scene_start_frame & SCENE_SNAP_CROC_FRAME_BIT)
                    ? ANIMAL_LEFT_X : ANIMAL_RIGHT_X;
                game->animal_visible =
                    (game->scene_start_frame & SCENE_SNAP_ANIMAL_VISIBLE_BIT) ? 1 : 0;
            }
        }
        for (int copy_index = 0; copy_index < 3; copy_index++)
            game->animal_copy_x[copy_index] =
                ((int)game->animal_base_x + 32 * copy_index) % FRAMEBUFFER_WIDTH;
    }

    /* ---- croc (F5D9..F5EE, F691..F6A1) ---- */
    if ((game->frame_counter & FRAME_EVERY_8_MASK) == 0) {
        if (game->croc_x >= MAX_X) game->croc_x = 0;
        else game->croc_x++;
    }
    game->croc_frame =
        ((game->scene_start_frame & SCENE_SNAP_CROC_FRAME_BIT) ? 2 : 0) +
        ((game->frame_counter & CROC_DEADLY_FRAME_BIT) ? 1 : 0);
    for (int copy_index = 0; copy_index < 3; copy_index++)
        game->croc_copy_x[copy_index] =
            ((int)game->croc_x + 32 * copy_index) % FRAMEBUFFER_WIDTH;

    /* ---- animated terrain ping-pong (F6BE..F6E9) ---- */
    if (game->scene_type == 2 && (game->frame_counter & ANIMATION_UPDATE_MASK) == 0) {
        uint8_t *anim_indices[2] = {
            &game->terrain_anim_index1, &game->terrain_anim_index2
        };
        for (int terrain_side = 0; terrain_side < 2; terrain_side++) {
            if (game->scene_start_frame & (1 << terrain_side)) {
                uint8_t anim_value = *anim_indices[terrain_side];
                if (anim_value < 8) {
                    if (anim_value == 6)
                        *anim_indices[terrain_side] = TERRAIN_ANIM_WRAP_VALUE;
                    else (*anim_indices[terrain_side])++;
                } else {
                    if (anim_value == 8) *anim_indices[terrain_side] = 1;
                    else (*anim_indices[terrain_side])--;
                }
            }
        }
    }
}

/* Sprite pose shown by the ROM at F714: stand/air/dead uses FFEA; grounded
   terrain or safe-croc uses walk frame from F81B indexed by lilly_x bit 0. */
static const uint8_t *lilly_visual_sprite(const Game *game)
{
    if ((game->lilly_flags & LILLY_FLAG_DEAD) || game->jumping || !game->lilly_grounded)
        return LILLY_STAND_SPRITE;
    return (game->lilly_x & 1) ? LILLY_WALK_SPRITE_1 : LILLY_WALK_SPRITE_0;
}

static int lilly_pixel_at(const Game *game, const uint8_t *sprite, int pixel_x, int pixel_y)
{
    int column = pixel_x - game->lilly_x;
    int row = pixel_y - (LILLY_BASE_Y + game->lilly_y_offset);
    if (column < 0 || column >= LILLY_WIDTH || row < 0 || row >= LILLY_HEIGHT)
        return 0;
    if ((game->lilly_reflect & LILLY_DIR_LEFT) || game->facing_direction < 0)
        column = 7 - column;
    return (sprite[row] & (HIGH_BIT_MASK >> column)) != 0;
}

/* TIA P0-P1 collision: compare actual sprite pixels, not boxes. */
static int sprite_overlaps_lilly(const Game *game, int sprite_x, int sprite_y,
                                 const uint8_t *sprite_rows, int row_count, int mirror)
{
    const uint8_t *lilly_sprite = lilly_visual_sprite(game);
    for (int row_index = 0; row_index < row_count; row_index++) {
        uint8_t row_bits = sprite_rows[row_index];
        for (int column_index = 0; column_index < 8; column_index++) {
            if (!(row_bits & (HIGH_BIT_MASK >> column_index))) continue;
            int pixel_x = sprite_x + (mirror ? 7 - column_index : column_index);
            int pixel_y = sprite_y + row_index;
            if (pixel_x >= FRAMEBUFFER_WIDTH) continue;
            if (lilly_pixel_at(game, lilly_sprite, pixel_x, pixel_y)) return 1;
        }
    }
    return 0;
}

static void check_collisions(Game *game)
{
    int touches_croc = 0;

    if (game->game_over || (game->lilly_flags & LILLY_FLAG_DEAD)) return;

    /* Crocs: wrapped copies at croc_x, croc_x+32, croc_x+64; rows 188..195.
       TIA P0-P1 collision is pixel based. */
    for (int copy_index = 0; copy_index < 3; copy_index++) {
        int croc_left = game->croc_copy_x[copy_index];
        const uint8_t *croc_sprite = CROC_ROWS[game->croc_frame];
        if (sprite_overlaps_lilly(game, croc_left, CROC_Y, croc_sprite, 8, 0)) {
            if (game->croc_frame == 0 || game->lilly_y_offset < LILLY_CROC_SAFE_Y) {
                kill_lilly(game);
                return;
            }
            touches_croc = 1;
        }
    }
    game->standing_on_croc = touches_croc;

    /* Animal: y 154..165; wrapped copies spaced 32 px. */
    if (game->animal_visible) {
        const uint8_t *animal_sprite = ANIMAL_ROWS[game->animal_frame];
        for (int copy_index = 0; copy_index < game->animal_copies; copy_index++) {
            if (sprite_overlaps_lilly(game, game->animal_copy_x[copy_index],
                                      ANIMAL_Y, animal_sprite, 12, 0)) {
                kill_lilly(game);
                return;
            }
        }
    }

    /* Hawk (REFP1 reflected). */
    if ((game->scene_type & 1) ||
        (game->scene_start_frame & SCENE_SNAP_HAWK_VISIBLE_BIT)) {
        const uint8_t *hawk_sprite = HAWK_ROWS[(game->frame_counter >> 4) & 1];
        int hawk_y = LILLY_BASE_Y + game->hawk_y_slot0;
        if (sprite_overlaps_lilly(game, game->hawk_x_slot0, hawk_y,
                                  hawk_sprite, 8, 1))
            kill_lilly(game);
    }
}

/* ---- ROM audio / music engine (F72C..F818, F99D, FADE, FAFD) ---------- */

/* FADE: bass pattern note (returns high nibble = note, low nibble = timing). */
static uint8_t get_bass_note(const Game *game)
{
    uint8_t transpose_base = (game->music_timer & 1)
        ? MUSIC_BASS_TRANSPOSE_B[game->bass_transpose & 3]
        : MUSIC_BASS_TRANSPOSE_A[game->bass_transpose & 3];
    uint8_t note_index = (uint8_t)(transpose_base + game->bass_fade_index);
    if (note_index >= 48) note_index = 47; /* table has 48 entries; exact index max 0x2F */
    return MUSIC_BASS_FADE_TABLE[note_index];
}

/* FAFD: update AUDFx and the decaying volume envelope AUDVx for a voice. */
static void update_audio_voice(Game *game, uint8_t note, int voice_index)
{
    uint8_t frequency_index = (uint8_t)(note >> 4);
    uint8_t *envelope = voice_index ? &game->bass_envelope : &game->melody_envelope;
    uint8_t decay_mask = voice_index ? game->bass_decay_mask : game->melody_decay_mask;

    if (frequency_index >= 14) frequency_index = 13; /* FBAD has 14 entries (0..13) */
    game->audio_frequency[voice_index] = MUSIC_FREQUENCY[frequency_index];

    if ((game->frame_counter & decay_mask) == 0 && *envelope != 0)
        (*envelope)--;
    game->audio_volume[voice_index] = (uint8_t)(*envelope & LOW_NIBBLE_MASK);
}

/* Called once per game frame after the game logic. Plays the same song
   patterns, bass line and jump/death/fall effects as the ROM. */
static void audio_engine_tick(Game *game)
{
    uint8_t note_byte = 0;

    /* Melody voice (pattern lookup and note timer). */
    if (game->melody_note_timer == 0) {
        uint8_t step_index;
        if (game->melody_step == 0) {
            /* End of pattern: advance timer and reload timbre/decay masks. */
            uint8_t next_music_timer = (game->music_timer == 0) ? MUSIC_TIMER_RELOAD
                : (uint8_t)(game->music_timer - 1);
            game->music_timer = next_music_timer;
            game->melody_timbre = MUSIC_TIMBRE[(next_music_timer >> 1) & 3];
            game->melody_decay_mask = MUSIC_DECAY_MASKS[(next_music_timer >> 3) & 3];
            game->bass_decay_mask = MUSIC_DECAY_MASKS[(next_music_timer >> 5) & 3];
            step_index = MUSIC_PATTERN_LAST_INDEX[game->music_pattern];
        } else {
            step_index = (uint8_t)(game->melody_step - 1);
        }

        /* Scan backwards over 0xF0..0xFF markers. */
        for (;;) {
            game->melody_step = step_index;
            note_byte = MUSIC_PATTERN_DATA[MUSIC_PATTERN_OFFSET[game->music_pattern] + step_index];
            if ((note_byte & HIGH_NIBBLE_MASK) != MUSIC_BASS_MARKER)
                break;
            game->bass_transpose = (uint8_t)(note_byte & LOW_NIBBLE_MASK);
            game->bass_note_timer = 0;
            game->bass_fade_index = 0;
            step_index--;
        }
        game->melody_note_timer = MUSIC_NOTE_DURATION[note_byte & LOW_NIBBLE_MASK];
        game->melody_envelope = AUDIO_VOLUME_MAX;
    }

    game->melody_note_timer = (uint8_t)(game->melody_note_timer - 1);
    game->audio_control[0] = (uint8_t)(game->melody_timbre & LOW_NIBBLE_MASK);
    update_audio_voice(game,
        MUSIC_PATTERN_DATA[MUSIC_PATTERN_OFFSET[game->music_pattern] + game->melody_step], 0);

    /* Bass voice: bass_fade_index counts down and reloads its hold count. */
    if (game->bass_note_timer == 0) {
        if (game->bass_fade_index == 0)
            game->bass_fade_index = MUSIC_BASS_START[game->music_timer & 1];
        else
            game->bass_fade_index--;
        {
            uint8_t note = get_bass_note(game);
            game->bass_note_timer = MUSIC_NOTE_DURATION[note & LOW_NIBBLE_MASK];
            game->bass_envelope = BASS_ENVELOPE_START;
        }
    }
    game->bass_note_timer = (uint8_t)(game->bass_note_timer - 1);
    if (game->effect_timer == 0) {
        game->audio_control[1] = (uint8_t)(game->melody_timbre & LOW_NIBBLE_MASK);
        update_audio_voice(game, get_bass_note(game), 1);
    }

    /* effect_timer drives the jump/death effect on voice 1; a low fall
       position (lilly_y_offset >= 0x4C) drives the fall whistle. */
    if (game->effect_timer != 0) {
        if (game->effect_is_death) {
            game->effect_timer = (uint8_t)(game->effect_timer - 1);
            game->audio_control[1] = AUDIO_CONTROL_DEATH;
            game->audio_frequency[1] = AUDIO_FREQ_DEATH;
            game->audio_volume[1] =
                (game->effect_timer == 0) ? AUDIO_VOLUME_OFF : AUDIO_VOLUME_MAX;
        } else {
            uint8_t note = JUMP_EFFECT_NOTES[game->effect_timer < 9 ? game->effect_timer : 8];
            game->audio_control[1] = AUDIO_CONTROL_JUMP;
            game->audio_frequency[1] = note;
            if ((game->frame_counter & FRAME_EVERY_4_MASK) == 0)
                game->effect_timer = (uint8_t)(game->effect_timer - 1);
            game->audio_volume[1] =
                (game->effect_timer == 0) ? AUDIO_VOLUME_OFF : AUDIO_VOLUME_MAX;
        }
        if (game->effect_timer == 0) game->effect_is_death = 0;
    } else if (game->lilly_y_offset >= FALL_WHISTLE_Y) {
        uint8_t fall_depth = (uint8_t)(game->lilly_y_offset - FALL_WHISTLE_Y);
        game->audio_control[1] = AUDIO_CONTROL_MUSIC;
        game->audio_frequency[1] = FALL_WHISTLE_NOISE[game->frame_counter];
        game->audio_volume[1] =
            (uint8_t)(((fall_depth >> 2) ^ AUDIO_VOLUME_MAX) & AUDIO_VOLUME_MAX);
    }
}

/* ---- main frame tick --------------------------------------------------- */

static void game_logic_tick(Game *game, Input input)
{
    int complete_scene = 0;
    int surface_found, surface_offset = -1;
    int grounded, started_jump = 0;

    if (input.difficulty_toggle) game->difficulty_a ^= 1;

    if (game->title) {
        game->frame_counter++;
        update_enemies(game);
        game->lilly_moving = 1;
        game->lilly_grounded = 1;
        if (input.fire || input.reset || input.up) game_new(game);
        return;
    }
    if (input.reset) {
        game_new(game);
        return;
    }
    if (game->game_over) {
        /* ROM with D1==0 skips hazards/movement/jump but still advances the
           frame and updates enemies; Lilly stays at home until Reset. */
        game->total_frames++;
        game->frame_counter++;
        update_enemies(game);
        if (input.fire) game_new(game);
        return;
    }

    game->total_frames++;
    game->frame_counter++;
    game->lilly_moving = 0;

    /* Countdown decrements every 8 frames while alive (F419). */
    if (!(game->lilly_flags & LILLY_FLAG_DEAD) &&
        (game->frame_counter & FRAME_EVERY_8_MASK) == 0) {
        countdown_decrement(game);
        if (game->countdown_mid_bcd == 0 && game->countdown_low_bcd == 0)
            kill_lilly(game);
    }

    update_enemies(game);

    /* Horizontal input: right has priority (F52F); 1 px every 4 frames.
       Death blocks movement; scene completes only while Right is held at 0x9F. */
    if (!(game->lilly_flags & LILLY_FLAG_DEAD)) {
        if (input.right) {
            game->facing_direction = 1;
            game->lilly_reflect = 0;
            game->lilly_moving = 1;
            if (game->lilly_x >= MAX_X) {
                complete_scene = 1;
            } else if ((game->frame_counter & FRAME_EVERY_4_MASK) == 0) {
                int next_x = game->lilly_x + 1;
                if (!lilly_overlaps_terrain(game, next_x, game->lilly_y_offset))
                    game->lilly_x = (uint8_t)next_x;
            }
        } else if (input.left) {
            game->facing_direction = -1;
            game->lilly_reflect = LILLY_DIR_LEFT;
            game->lilly_moving = 1;
            if ((game->frame_counter & FRAME_EVERY_4_MASK) == 0 &&
                game->lilly_x > 8) {
                int next_x = game->lilly_x - 1;
                if (!lilly_overlaps_terrain(game, next_x, game->lilly_y_offset))
                    game->lilly_x = (uint8_t)next_x;
            }
        }
    }

    /* Terrain support / jump input (F4B5/F4D6). */
    surface_found = terrain_support_offset(game, game->lilly_x, &surface_offset);
    game->ground_y_offset = surface_found ? surface_offset : -1;
    grounded = !(game->lilly_flags & LILLY_FLAG_DEAD) && !game->jumping &&
               (game->standing_on_croc ||
                (surface_found && game->lilly_y_offset == (uint8_t)surface_offset));
    if (grounded) {
        if (!(input.fire || input.up)) {
            game->lilly_flags &= (uint8_t)~LILLY_FLAG_FIRE_HELD;
            game->jump_counter = 0;
        } else if (!(game->lilly_flags & LILLY_FLAG_FIRE_HELD)) {
            game->jumping = 1;
            game->lilly_flags |= LILLY_FLAG_JUMPING | LILLY_FLAG_FIRE_HELD;
            game->jump_counter = 0;
            game->fast_jump_steps = 0;
            game->lilly_y_offset = (uint8_t)(game->lilly_y_offset >= 4
                ? game->lilly_y_offset - 4 : 0);
            game->effect_timer = JUMP_TIMER_START;
            game->effect_is_death = 0;
            game->lilly_grounded = 0;
            started_jump = 1;
        }
    }

    if (started_jump) {
        /* Initial BD-=4 was applied above; trajectory starts next frame (F4B5
           jumps straight to F51D, like the ROM). */
    } else if (game->jumping) {
        /* F4ED: C8>=0x1C or PF collision ends jump; C8<0x0C rises 4 px every
           frame, then 1 px on even frames until C8 reaches 0x1C. */
        if (game->jump_counter >= LILLY_JUMP_APEX ||
            lilly_overlaps_terrain(game, game->lilly_x, game->lilly_y_offset)) {
            game->jumping = 0;
            game->lilly_flags &= (uint8_t)~LILLY_FLAG_JUMPING;
        } else if (game->jump_counter < LILLY_JUMP_FAST_LIMIT) {
            game->lilly_y_offset = (uint8_t)(game->lilly_y_offset >= 4
                ? game->lilly_y_offset - 4 : 0);
            game->jump_counter = (uint8_t)(game->jump_counter + 4);
        } else if ((game->frame_counter & 1) == 0) {
            if (game->lilly_y_offset > 0) game->lilly_y_offset--;
            game->jump_counter++;
        }
    } else if (game->lilly_flags & LILLY_FLAG_DEAD) {
        /* Dead (F450/F457/F4AB): wait on support until D2 timer expires,
           otherwise fall by gravity; BD>=0x80 respawns immediately. */
        int dead_supported =
            (surface_found && game->lilly_y_offset == (uint8_t)surface_offset) ||
            (game->standing_on_croc &&
             game->lilly_y_offset >= LILLY_CROC_SAFE_Y);
        if (game->lilly_y_offset >= LILLY_RESPAWN_Y) {
            respawn_lilly(game);
            return;
        }
        if (dead_supported) {
            if (game->effect_timer == 0) {
                respawn_lilly(game);
                return;
            }
        } else if ((game->frame_counter & 1) == 0 &&
                   game->lilly_y_offset < LILLY_Y_LIMIT) {
            game->lilly_y_offset++;
        }
    } else {
        /* Gravity/ground settle on even frames (F493/F4E2). A safe croc
           supports Lilly and keeps her current height (F4AB). */
        if ((game->frame_counter & 1) == 0) {
            if (!game->standing_on_croc) {
                if (surface_found && game->lilly_y_offset >= (uint8_t)surface_offset) {
                    game->lilly_y_offset = (uint8_t)surface_offset;
                } else if (game->lilly_y_offset < LILLY_Y_LIMIT) {
                    game->lilly_y_offset++;
                }
            }
        }
    }

    /* PF collision while falling/walking: keep Lilly on the surface. */
    if (!game->jumping && !(game->lilly_flags & LILLY_FLAG_DEAD) &&
        lilly_overlaps_terrain(game, game->lilly_x, game->lilly_y_offset)) {
        int closest_y_offset = LILLY_Y_SEARCH_NONE;
        for (int pixel_offset = 0; pixel_offset < LILLY_WIDTH; pixel_offset++) {
            int surface_y = terrain_surface_y(game, game->lilly_x + pixel_offset);
            if (surface_y >= 0 && surface_y - GROUND_Y_CALIBRATION < closest_y_offset)
                closest_y_offset = surface_y - GROUND_Y_CALIBRATION;
        }
        if (closest_y_offset != LILLY_Y_SEARCH_NONE &&
            game->lilly_y_offset > closest_y_offset)
            game->lilly_y_offset = (uint8_t)closest_y_offset;
    }

    /* Update grounded pose used by rendering/collision (ROM F714). */
    game->lilly_grounded = !(game->lilly_flags & LILLY_FLAG_DEAD) && !game->jumping &&
        (game->standing_on_croc ||
         (surface_found && game->lilly_y_offset == (uint8_t)surface_offset));

    /* Fall death if below crocs (F42E/F432). */
    if (!(game->lilly_flags & LILLY_FLAG_DEAD) &&
        game->lilly_y_offset >= LILLY_FALL_DEATH_Y && !game->standing_on_croc)
        kill_lilly(game);

    check_collisions(game);
    if (!(game->lilly_flags & LILLY_FLAG_DEAD) && !game->jumping)
        game->lilly_grounded = game->standing_on_croc ||
            (surface_found && game->lilly_y_offset == (uint8_t)surface_offset);
    else
        game->lilly_grounded = 0;

    /* Scene complete: only when Right is held and B8>=0x9F (F54A). */
    if (complete_scene && !(game->lilly_flags & LILLY_FLAG_DEAD) && !game->game_over) {
        add_score(game, countdown_value(game));
        game->lives = bcd_increment(game->lives);
        game->scene_number = bcd_increment(game->scene_number);
        game->scene_counter++;
        game->scene_type = (uint8_t)(game->scene_counter & 3);
        game->lilly_x = 8;
        game->facing_direction = 1;
        game->lilly_reflect = 0;
        game->lilly_moving = 0;
        countdown_reset(game);
        setup_scene(game);
        game->lilly_x = 8;
        surface_found = terrain_support_offset(game, game->lilly_x, &surface_offset);
        game->lilly_grounded = surface_found &&
            game->lilly_y_offset == (uint8_t)surface_offset;
    }
}

void game_tick(Game *game, Input input)
{
    game_logic_tick(game, input);
    audio_engine_tick(game);
}
