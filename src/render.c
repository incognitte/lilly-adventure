/* Renderer: ROM-style 160x270 TIA colour framebuffer -> SDL2 texture. */
#include "render.h"
#include "data.h"
#include "tia_palette.h"
#include "defs.h"
#include <SDL.h>
#include <stdio.h>
#include <string.h>

/* Framebuffer sentinel for TV blank. TIA colour 0x00 is nearblack, so the
   presenter maps this sentinel to pure black (0, 0, 0). */
#define FRAMEBUFFER_BLANK 0xFF
#define ARGB_OPAQUE 0xFF000000u

/* The TIA capture includes PAL blanking: 8 blank columns on the left and
   36 blank rows at the bottom. Show only the active 152x234 picture. */
#define ACTIVE_LEFT 8
#define ACTIVE_TOP 0
#define ACTIVE_WIDTH 152
#define ACTIVE_HEIGHT 234

/* A PAL TV picture is 4:3. Map the active picture to a 4:3 TV canvas:
   312x234 square-pixel units. */
#define TV_CANVAS_WIDTH (ACTIVE_HEIGHT * 4 / 3)
#define TV_CANVAS_HEIGHT ACTIVE_HEIGHT

static SDL_Window *s_window;
static SDL_Renderer *s_renderer;
static SDL_Texture *s_texture;

static const uint8_t LILLY_ROW_COLORS[16] = {
    0x00, 0x00, 0x00, 0x4C, 0x4C, 0x4C, 0xA8, 0xA8,
    0x46, 0xA8, 0xA8, 0xA8, 0xA8, 0xA8, 0x4C, 0x88
};

static void put_pixel(uint8_t framebuffer[FRAMEBUFFER_HEIGHT][FRAMEBUFFER_WIDTH],
                      int x, int y, uint8_t color)
{
    if (x >= 0 && x < FRAMEBUFFER_WIDTH && y >= 0 && y < FRAMEBUFFER_HEIGHT)
        framebuffer[y][x] = color;
}

static uint8_t resolve_map_code(int map_code, const uint8_t palette[14])
{
    if (map_code >= 0 && map_code <= 13) return palette[map_code];
    switch (map_code) {
    case MAP_BROWN: return COLOR_TERRAIN;
    case MAP_PURPLE: return COLOR_STATUS_BG;
    case MAP_LIME: return COLOR_DIGIT;
    case MAP_NEAR_BLACK: return COLOR_BLACK;
    default: return FRAMEBUFFER_BLANK;
    }
}

static void draw_static_row(
    uint8_t framebuffer[FRAMEBUFFER_HEIGHT][FRAMEBUFFER_WIDTH],
    int y, const uint8_t palette[14])
{
    int rle_index = STATIC_ROW_OFFSETS[y];
    int x = 0;
    for (;;) {
        int run_length = STATIC_ROW_RLE[rle_index++];
        int map_code = STATIC_ROW_RLE[rle_index++];
        if (run_length == 0) break;
        uint8_t color = resolve_map_code(map_code, palette);
        for (int i = 0; i < run_length && x < FRAMEBUFFER_WIDTH; i++, x++)
            framebuffer[y][x] = color;
    }
    while (x < FRAMEBUFFER_WIDTH) framebuffer[y][x++] = FRAMEBUFFER_BLANK;
}

static void draw_sprite(
    uint8_t framebuffer[FRAMEBUFFER_HEIGHT][FRAMEBUFFER_WIDTH],
    int x, int y, const uint8_t *sprite_rows, int row_count,
    uint8_t color, const uint8_t *row_colors, int mirror)
{
    for (int row_index = 0; row_index < row_count; row_index++) {
        uint8_t row_bits = sprite_rows[row_index];
        uint8_t pixel_color = row_colors ? row_colors[row_index] : color;
        for (int bit_index = 0; bit_index < 8; bit_index++) {
            if (!(row_bits & (HIGH_BIT_MASK >> bit_index))) continue;
            int pixel_x = mirror ? x + (7 - bit_index) : x + bit_index;
            put_pixel(framebuffer, pixel_x, y + row_index, pixel_color);
        }
    }
}

static void draw_digit_at_slot(
    uint8_t framebuffer[FRAMEBUFFER_HEIGHT][FRAMEBUFFER_WIDTH],
    int digit, int y, int digit_slot)
{
    if (digit < 0 || digit > 9) return;
    int x = 56 + 8 * digit_slot;
    draw_sprite(framebuffer, x, y, FONT_DIGITS[digit], 8, COLOR_DIGIT, NULL, 0);
}

static void draw_bcd_digits(
    uint8_t framebuffer[FRAMEBUFFER_HEIGHT][FRAMEBUFFER_WIDTH],
    uint8_t high_bcd, uint8_t mid_bcd, uint8_t low_bcd,
    int y, int blank_mask)
{
    int digits[6];
    int blank[6] = {0, 0, 0, 0, 0, 0};
    digits[0] = high_bcd >> 4; digits[1] = high_bcd & LOW_NIBBLE_MASK;
    digits[2] = mid_bcd >> 4;  digits[3] = mid_bcd & LOW_NIBBLE_MASK;
    digits[4] = low_bcd >> 4;  digits[5] = low_bcd & LOW_NIBBLE_MASK;

    /* FA72: blank leading zero pointers until the first nonzero pointer.
       The loop checks pointer slots 0..4 (X=0..8); slot 5 is never blanked. */
    for (int digit_index = 0; digit_index < 5; digit_index++) {
        if (digits[digit_index] != 0) break;
        blank[digit_index] = 1;
    }
    for (int digit_index = 0; digit_index < 6; digit_index++) {
        if (blank_mask & (1 << digit_index)) blank[digit_index] = 1;
        if (!blank[digit_index])
            draw_digit_at_slot(framebuffer, digits[digit_index], y, digit_index);
    }
}

static void render_game_frame(
    const Game *game,
    uint8_t framebuffer[FRAMEBUFFER_HEIGHT][FRAMEBUFFER_WIDTH])
{
    /* Static background rows (cleaned map from ROM screenshots). */
    for (int y = 0; y < FRAMEBUFFER_HEIGHT; y++) {
        if (game->title && y >= 232) {
            for (int x = 0; x < FRAMEBUFFER_WIDTH; x++)
                framebuffer[y][x] = FRAMEBUFFER_BLANK;
            continue;
        }
        if (game->title && y == 231) {
            for (int x = 0; x < FRAMEBUFFER_WIDTH; x++) {
                if (x < 8) framebuffer[y][x] = COLOR_BLACK;
                else if (x <= 115) framebuffer[y][x] = COLOR_STATUS_BG;
                else framebuffer[y][x] = FRAMEBUFFER_BLANK;
            }
            continue;
        }
        draw_static_row(framebuffer, y, game->palette);
    }

    /* Dynamic terrain rows 166..196. */
    for (int y = 166; y <= 196; y++) {
        int band = (y - 166) / 4;
        if (band > 4) band = 4;
        int playfield1 = terrain_band_pf1(game, band);
        int playfield2 = terrain_band_pf2(game, band);
        for (int x = 0; x < FRAMEBUFFER_WIDTH; x++) {
            if (x < 8) {
                /* One scanline of the playfield spills into the left border. */
                framebuffer[y][x] = (y == 186) ? COLOR_TERRAIN : FRAMEBUFFER_BLANK;
                continue;
            }
            int mirrored_x = (x < 80) ? x : 159 - x;
            int terrain_bit;
            if (mirrored_x < 16)
                terrain_bit = (PF0_SOLID_LEFT >> (4 + mirrored_x / 4)) & 1;
            else if (mirrored_x < 48)
                terrain_bit = (playfield1 >> (7 - (mirrored_x - 16) / 4)) & 1;
            else
                terrain_bit = (playfield2 >> ((mirrored_x - 48) / 4)) & 1;
            framebuffer[y][x] = terrain_bit ? COLOR_TERRAIN : game->palette[13];
        }
    }

    /* Animated-terrain scenes stretch the status band by one extra row. */
    if (!game->title && game->scene_type == 2) {
        for (int y = 233; y <= 234; y++) {
            for (int x = 0; x < FRAMEBUFFER_WIDTH; x++)
                framebuffer[y][x] = (x < 8) ? COLOR_BLACK : COLOR_STATUS_BG;
        }
    }

    /* Crocs: y 188. TIA copies wrap at x=160: (croc_x + 32*k) % 160. */
    for (int copy_index = 0; copy_index < 3; copy_index++) {
        int croc_left = ((int)game->croc_x + 32 * copy_index) % FRAMEBUFFER_WIDTH;
        draw_sprite(framebuffer, croc_left, 188,
                    CROC_ROWS[game->croc_frame], 8, COLOR_CROC, NULL, 0);
    }

    /* Animal: y 154. TIA copies wrap at x=160: (animal_x + 32*k) % 160. */
    if (game->animal_visible) {
        for (int copy_index = 0; copy_index < game->animal_copies; copy_index++) {
            int animal_left = ((int)game->animal_base_x + 32 * copy_index) % FRAMEBUFFER_WIDTH;
            draw_sprite(framebuffer, animal_left, 154,
                        ANIMAL_ROWS[game->animal_frame], 12, COLOR_ANIMAL, NULL, 0);
        }
    }

    /* Hawk: visible if scene_type is odd or scene_start_frame bit 7 is set. */
    if ((game->scene_type & 1) || (game->scene_start_frame & SCENE_SNAP_HAWK_VISIBLE_BIT)) {
        /* Hawk is drawn reflected (REFP1). */
        draw_sprite(framebuffer, game->hawk_x_slot0, 112 + game->hawk_y_slot0,
                    HAWK_ROWS[(game->frame_counter >> 4) & 1], 8, COLOR_BLACK, NULL, 1);
    }

    /* Lilly: ROM F714 uses FFEA when dead/jumping/airborne, else walk F81B[x&1]
       when grounded on terrain or a safe croc. */
    {
        const uint8_t *lilly_sprite;
        if ((game->lilly_flags & LILLY_FLAG_DEAD) || game->jumping ||
            (!game->title && !game->lilly_grounded)) {
            lilly_sprite = LILLY_STAND_SPRITE;
        } else if (game->lilly_grounded || game->title) {
            lilly_sprite = (game->lilly_x & 1)
                ? LILLY_WALK_SPRITE_1 : LILLY_WALK_SPRITE_0;
        } else {
            lilly_sprite = LILLY_STAND_SPRITE;
        }
        draw_sprite(framebuffer, game->lilly_x, 112 + game->lilly_y_offset,
                    lilly_sprite, 16, 0, LILLY_ROW_COLORS,
                    (game->lilly_reflect & LILLY_DIR_LEFT) || game->facing_direction < 0);
    }

    /* Top title banner or countdown digits rows 3..10. */
    if (game->title) {
        for (int y = 0; y < 8; y++)
            for (int x = 0; x < 48; x++)
                if (TITLE_BANNER[y][x])
                    put_pixel(framebuffer, 56 + x, 3 + y, COLOR_DIGIT);
    } else {
        draw_bcd_digits(framebuffer, game->countdown_high_bcd,
                        game->countdown_mid_bcd, game->countdown_low_bcd, 3, 0);
    }

    /* Score rows 204..211; lives/scene rows 220..227 (effect timer slots blanked). */
    draw_bcd_digits(framebuffer, game->score_high_bcd, game->score_mid_bcd,
                    game->score_low_bcd, 204, 0);
    draw_bcd_digits(framebuffer, game->lives, game->effect_timer,
                    game->scene_number, 220, (1 << 2) | (1 << 3));
}

void render_frame(const Game *game,
                  uint8_t framebuffer[FRAMEBUFFER_HEIGHT][FRAMEBUFFER_WIDTH])
{
    render_game_frame(game, framebuffer);
}

int render_init(void)
{
    int scale = 3;
    SDL_DisplayMode display_mode;

    if (SDL_Init(SDL_INIT_VIDEO) != 0) {
        fprintf(stderr, "SDL_Init failed: %s\n", SDL_GetError());
        return -1;
    }
    if (SDL_GetDesktopDisplayMode(0, &display_mode) == 0) {
        while (scale > 1 &&
               (TV_CANVAS_WIDTH * scale > display_mode.w - 64 ||
                TV_CANVAS_HEIGHT * scale > display_mode.h - 96))
            scale--;
    }
    s_window = SDL_CreateWindow("Lily Adventure",
                                SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED,
                                TV_CANVAS_WIDTH * scale,
                                TV_CANVAS_HEIGHT * scale,
                                SDL_WINDOW_RESIZABLE | SDL_WINDOW_ALLOW_HIGHDPI);
    if (!s_window) {
        fprintf(stderr, "SDL_CreateWindow failed: %s\n", SDL_GetError());
        SDL_Quit();
        return -1;
    }
    SDL_SetWindowMinimumSize(s_window, 320, 240);
    SDL_SetHint(SDL_HINT_RENDER_SCALE_QUALITY, "nearest");
    s_renderer = SDL_CreateRenderer(s_window, -1, SDL_RENDERER_ACCELERATED);
    if (!s_renderer) s_renderer = SDL_CreateRenderer(s_window, -1, 0);
    if (!s_renderer) {
        fprintf(stderr, "SDL_CreateRenderer failed: %s\n", SDL_GetError());
        SDL_DestroyWindow(s_window);
        s_window = NULL;
        SDL_Quit();
        return -1;
    }
    s_texture = SDL_CreateTexture(s_renderer, SDL_PIXELFORMAT_ARGB8888,
                                  SDL_TEXTUREACCESS_STREAMING,
                                  FRAMEBUFFER_WIDTH, FRAMEBUFFER_HEIGHT);
    if (!s_texture) {
        fprintf(stderr, "SDL_CreateTexture failed: %s\n", SDL_GetError());
        SDL_DestroyRenderer(s_renderer);
        SDL_DestroyWindow(s_window);
        s_renderer = NULL;
        s_window = NULL;
        SDL_Quit();
        return -1;
    }
    SDL_SetTextureBlendMode(s_texture, SDL_BLENDMODE_NONE);
    return 0;
}

void render_shutdown(void)
{
    if (s_texture) SDL_DestroyTexture(s_texture);
    if (s_renderer) SDL_DestroyRenderer(s_renderer);
    if (s_window) SDL_DestroyWindow(s_window);
    s_texture = NULL;
    s_renderer = NULL;
    s_window = NULL;
    SDL_Quit();
}

void render_present(
    const uint8_t framebuffer[FRAMEBUFFER_HEIGHT][FRAMEBUFFER_WIDTH])
{
    int output_width = FRAMEBUFFER_WIDTH;
    int output_height = FRAMEBUFFER_HEIGHT;
    int draw_width, draw_height;
    SDL_Rect source_rect = { ACTIVE_LEFT, ACTIVE_TOP,
                             ACTIVE_WIDTH, ACTIVE_HEIGHT };
    SDL_Rect dest_rect;
    void *pixels;
    int pitch;

    if (!s_renderer || !s_texture) return;

    if (SDL_LockTexture(s_texture, NULL, &pixels, &pitch) == 0) {
        for (int y = 0; y < FRAMEBUFFER_HEIGHT; y++) {
            uint32_t *row_pixels = (uint32_t *)((uint8_t *)pixels + y * pitch);
            for (int x = 0; x < FRAMEBUFFER_WIDTH; x++) {
                uint8_t color_index = framebuffer[y][x];
                if (color_index == FRAMEBUFFER_BLANK) {
                    row_pixels[x] = ARGB_OPAQUE;
                } else {
                    const uint8_t *rgb_color = TIA_PALETTE_RGB[color_index];
                    row_pixels[x] = ARGB_OPAQUE |
                                    ((uint32_t)rgb_color[0] << 16) |
                                    ((uint32_t)rgb_color[1] << 8) |
                                    (uint32_t)rgb_color[2];
                }
            }
        }
        SDL_UnlockTexture(s_texture);
    }

    SDL_GetRendererOutputSize(s_renderer, &output_width, &output_height);
    if (output_width <= 0) output_width = FRAMEBUFFER_WIDTH;
    if (output_height <= 0) output_height = FRAMEBUFFER_HEIGHT;

    /* Keep the 4:3 PAL TV aspect ratio and crisp pixel art. Use the largest
       integer nearest-neighbour scale of the 312x234 TV canvas that fits,
       centred with black bars. Below 312x234, fit fractionally at 4:3. */
    int scale_x = output_width / TV_CANVAS_WIDTH;
    int scale_y = output_height / TV_CANVAS_HEIGHT;
    int scale = scale_x < scale_y ? scale_x : scale_y;
    if (scale >= 1) {
        draw_width = TV_CANVAS_WIDTH * scale;
        draw_height = TV_CANVAS_HEIGHT * scale;
    } else {
        if ((long)output_width * 3 >= (long)output_height * 4) {
            draw_height = output_height;
            draw_width = (int)((long)output_height * 4 / 3);
        } else {
            draw_width = output_width;
            draw_height = (int)((long)output_width * 3 / 4);
        }
        if (draw_width < 1) draw_width = 1;
        if (draw_height < 1) draw_height = 1;
    }
    dest_rect.x = (output_width - draw_width) / 2;
    dest_rect.y = (output_height - draw_height) / 2;
    dest_rect.w = draw_width;
    dest_rect.h = draw_height;

    SDL_SetRenderDrawColor(s_renderer, 0, 0, 0, 255);
    SDL_RenderClear(s_renderer);
    SDL_RenderCopy(s_renderer, s_texture, &source_rect, &dest_rect);
    SDL_RenderPresent(s_renderer);
}
