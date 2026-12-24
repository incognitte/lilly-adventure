/* Lily Adventure - Atari 2600 ROM reimplementation for SDL2. */
#define _POSIX_C_SOURCE 200809L
#include <SDL.h>
#include <signal.h>
#include <stdio.h>
#include <string.h>
#include <time.h>

#include "audio.h"
#include "game.h"
#include "render.h"

static volatile sig_atomic_t quit_requested = 0;

static void handle_signal(int signal_number)
{
    (void)signal_number;
    quit_requested = 1;
}

int main(int argc, char **argv)
{
    Game game;
    static uint8_t framebuffer[FRAMEBUFFER_HEIGHT][FRAMEBUFFER_WIDTH];
    uint64_t counter_frequency;
    uint64_t frame_step;
    uint64_t next_frame_time;

    (void)argc;
    (void)argv;

    signal(SIGINT, handle_signal);
    signal(SIGTERM, handle_signal);

    if (render_init() != 0) return 1;
    if (audio_init() != 0)
        fprintf(stderr, "SDL audio unavailable; running without sound\n");
    game_init(&game);

    counter_frequency = SDL_GetPerformanceFrequency();
    frame_step = counter_frequency / 60;
    next_frame_time = SDL_GetPerformanceCounter();

    while (!quit_requested) {
        SDL_Event event;
        Input input;
        const Uint8 *keyboard;
        uint64_t current_time;

        memset(&input, 0, sizeof(input));
        while (SDL_PollEvent(&event)) {
            if (event.type == SDL_QUIT) {
                quit_requested = 1;
            } else if (event.type == SDL_WINDOWEVENT &&
                       event.window.event == SDL_WINDOWEVENT_CLOSE) {
                quit_requested = 1;
            } else if (event.type == SDL_KEYDOWN && !event.key.repeat) {
                switch (event.key.keysym.sym) {
                case SDLK_ESCAPE: case SDLK_q:
                    quit_requested = 1;
                    break;
                case SDLK_SPACE: case SDLK_UP: case SDLK_w: case SDLK_z:
                    input.fire = 1;
                    break;
                case SDLK_RETURN: case SDLK_KP_ENTER: case SDLK_r:
                    input.reset = 1;
                    break;
                case SDLK_b:
                    input.difficulty_toggle = 1;
                    break;
                default:
                    break;
                }
            }
        }
        if (quit_requested) break;

        keyboard = SDL_GetKeyboardState(NULL);
        if (keyboard[SDL_SCANCODE_LEFT] || keyboard[SDL_SCANCODE_A])
            input.left = 1;
        if (keyboard[SDL_SCANCODE_RIGHT] || keyboard[SDL_SCANCODE_D])
            input.right = 1;

        game_tick(&game, input);
        audio_play_frame(game.audio_control[0], game.audio_frequency[0],
                         game.audio_volume[0], game.audio_control[1],
                         game.audio_frequency[1], game.audio_volume[1]);
        render_frame(&game, framebuffer);
        render_present(framebuffer);

        next_frame_time += frame_step;
        current_time = SDL_GetPerformanceCounter();
        if (next_frame_time > current_time) {
            uint64_t nanoseconds =
                (next_frame_time - current_time) * 1000000000ULL / counter_frequency;
            struct timespec sleep_time;
            sleep_time.tv_sec = (time_t)(nanoseconds / 1000000000ULL);
            sleep_time.tv_nsec = (long)(nanoseconds % 1000000000ULL);
            nanosleep(&sleep_time, NULL);
        } else if (current_time - next_frame_time > frame_step * 4) {
            next_frame_time = current_time;
        }
    }

    audio_shutdown();
    render_shutdown();
    return 0;
}
