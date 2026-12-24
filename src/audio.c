/* TIA audio synthesis and SDL2 output for the Lilly Adventure port.
 * Two independent TIA sound channels are modelled after Gopher2600's
 * hardware/tia/audio implementation (same phase0/phase1 noise and pulse
 * counters). The game engine updates AUDC/AUDF/AUDV once per frame; this
 * module turns those register values into a 48 kHz mono S16 stream. */
#include "audio.h"
#include "defs.h"
#include <SDL.h>

/* PAL TIA colour clock / 114 = audio reference clock (about 31.1 kHz). */
#define TIA_AUDIO_REFERENCE_HZ (3546894.0 / 114.0)
#define MAX_FRAME_SAMPLES 4096

typedef struct {
    uint8_t control;   /* AUDC, 4-bit */
    uint8_t frequency; /* AUDF, 5-bit */
    uint8_t volume;    /* AUDV, 4-bit */

    uint8_t clock_enable;
    uint8_t noise_feedback;
    uint8_t noise_counter_bit4;
    uint8_t pulse_counter_hold;

    uint8_t divider_counter;
    uint8_t pulse_counter;
    uint8_t noise_counter;
} TiaVoice;

static SDL_AudioDeviceID s_audio_device;
static int s_sample_rate;
static double s_frame_sample_accumulator;
static double s_tia_phase;
static uint8_t s_held_levels[2];
static TiaVoice s_voices[2];
static int16_t s_mix_table[31];

/* ---- TIA channel model (Gopher2600 audio/channels.go) ------------------ */

static void update_voice_phase0(TiaVoice *voice)
{
    if (voice->clock_enable) {
        voice->noise_counter_bit4 =
            (uint8_t)((voice->noise_counter & AUDIO_COUNTER_BIT_0) != 0);

        switch (voice->control & AUDIO_CONTROL_PHASE0_MASK) {
        case 0:
        case 1:
            voice->pulse_counter_hold = 0;
            break;
        case 2:
            voice->pulse_counter_hold = (uint8_t)(
                (voice->noise_counter & AUDIO_NOISE_HOLD_MASK) !=
                AUDIO_COUNTER_BIT_1);
            break;
        case 3:
            voice->pulse_counter_hold = (uint8_t)!voice->noise_counter_bit4;
            break;
        }

        switch (voice->control & AUDIO_CONTROL_PHASE0_MASK) {
        case 0:
            voice->noise_feedback = (uint8_t)(
                (((voice->pulse_counter ^ voice->noise_counter) &
                  AUDIO_COUNTER_BIT_0) != 0) ||
                !(voice->noise_counter != 0 ||
                  voice->pulse_counter != AUDIO_PULSE_MATCH) ||
                ((voice->control & AUDIO_CONTROL_PHASE_MASK) == 0));
            break;
        default: {
            uint8_t noise_bit =
                (uint8_t)((voice->noise_counter & AUDIO_COUNTER_BIT_2) != 0);
            voice->noise_feedback = (uint8_t)(
                ((noise_bit ^ (voice->noise_counter & AUDIO_COUNTER_BIT_0)) != 0) ||
                (voice->noise_counter == 0));
            break;
        }
        }
    }

    voice->clock_enable = (uint8_t)(voice->divider_counter == voice->frequency);
    if (voice->divider_counter == voice->frequency ||
        voice->divider_counter == AUDIO_FREQUENCY_MASK)
        voice->divider_counter = 0;
    else
        voice->divider_counter++;
}

static void update_voice_phase1(TiaVoice *voice)
{
    if (!voice->clock_enable) return;

    int pulse_feedback = 0;
    switch (voice->control >> 2) {
    case 0: {
        uint8_t pulse_bit =
            (uint8_t)((voice->pulse_counter & AUDIO_COUNTER_BIT_1) != 0);
        pulse_feedback =
            ((pulse_bit ^ (voice->pulse_counter & AUDIO_COUNTER_BIT_0)) != 0) &&
            (voice->pulse_counter != AUDIO_PULSE_MATCH) &&
            ((voice->control & AUDIO_CONTROL_PHASE0_MASK) != 0);
        break;
    }
    case 1:
        pulse_feedback = (voice->pulse_counter & AUDIO_COUNTER_BIT_3) == 0;
        break;
    case 2:
        pulse_feedback = !voice->noise_counter_bit4;
        break;
    case 3:
        pulse_feedback = !((voice->pulse_counter & AUDIO_COUNTER_BIT_1) != 0 ||
                           (voice->pulse_counter & AUDIO_PULSE_HOLD_MASK) == 0);
        break;
    default:
        break;
    }

    voice->noise_counter >>= 1;
    if (voice->noise_feedback) voice->noise_counter |= AUDIO_COUNTER_BIT_4;

    if (!voice->pulse_counter_hold) {
        voice->pulse_counter =
            (uint8_t)(~((voice->pulse_counter >> 1)) & AUDIO_PULSE_SHIFT_MASK);
        if (pulse_feedback) voice->pulse_counter |= AUDIO_COUNTER_BIT_3;
    }
}

static uint8_t voice_output_level(const TiaVoice *voice)
{
    return (uint8_t)((voice->pulse_counter & AUDIO_COUNTER_BIT_0) * voice->volume);
}

static void step_voice(TiaVoice *voice)
{
    update_voice_phase0(voice);
    update_voice_phase1(voice);
}

/* ---- SDL2 queue audio backend ------------------------------------------ */

int audio_init(void)
{
    SDL_AudioSpec desired_spec, obtained_spec;
    int mix_index;

    for (mix_index = 0; mix_index <= 30; mix_index++) {
        s_mix_table[mix_index] =
            (int16_t)(AUDIO_SAMPLE_MAX * ((float)mix_index / 30.0f) *
                      (60.0f / (30.0f + (float)mix_index)));
    }

    if (SDL_InitSubSystem(SDL_INIT_AUDIO) != 0) return -1;

    SDL_zero(desired_spec);
    desired_spec.freq = 48000;
    desired_spec.format = AUDIO_S16SYS;
    desired_spec.channels = 1;
    desired_spec.samples = 1024;

    s_audio_device = SDL_OpenAudioDevice(NULL, 0, &desired_spec,
                                         &obtained_spec, 0);
    if (!s_audio_device) {
        desired_spec.freq = 44100;
        s_audio_device = SDL_OpenAudioDevice(NULL, 0, &desired_spec,
                                             &obtained_spec, 0);
    }
    if (!s_audio_device) {
        SDL_QuitSubSystem(SDL_INIT_AUDIO);
        return -1;
    }

    s_sample_rate = obtained_spec.freq;
    s_frame_sample_accumulator = 0.0;
    s_tia_phase = 0.0;
    s_held_levels[0] = s_held_levels[1] = 0;
    {
        static const int16_t silence[MAX_FRAME_SAMPLES];
        int prebuffer_samples = (int)((long)s_sample_rate * 2 / 60);
        if (prebuffer_samples > MAX_FRAME_SAMPLES)
            prebuffer_samples = MAX_FRAME_SAMPLES;
        SDL_QueueAudio(s_audio_device, silence,
                       (Uint32)(prebuffer_samples * (int)sizeof(int16_t)));
    }
    SDL_PauseAudioDevice(s_audio_device, 0);
    return 0;
}

void audio_shutdown(void)
{
    if (s_audio_device) {
        SDL_CloseAudioDevice(s_audio_device);
        s_audio_device = 0;
        SDL_QuitSubSystem(SDL_INIT_AUDIO);
    }
}

void audio_play_frame(uint8_t control0, uint8_t frequency0, uint8_t volume0,
                      uint8_t control1, uint8_t frequency1, uint8_t volume1)
{
    static int16_t samples[MAX_FRAME_SAMPLES];
    int sample_count, sample_index;

    s_voices[0].control = control0 & AUDIO_CONTROL_MASK;
    s_voices[0].frequency = frequency0 & AUDIO_FREQUENCY_MASK;
    s_voices[0].volume = volume0 & AUDIO_VOLUME_MASK;
    s_voices[1].control = control1 & AUDIO_CONTROL_MASK;
    s_voices[1].frequency = frequency1 & AUDIO_FREQUENCY_MASK;
    s_voices[1].volume = volume1 & AUDIO_VOLUME_MASK;

    if (!s_audio_device) return;

    s_frame_sample_accumulator += (double)s_sample_rate / 60.0;
    sample_count = (int)s_frame_sample_accumulator;
    s_frame_sample_accumulator -= (double)sample_count;
    if (sample_count <= 0) return;
    if (sample_count > MAX_FRAME_SAMPLES) sample_count = MAX_FRAME_SAMPLES;

    for (sample_index = 0; sample_index < sample_count; sample_index++) {
        s_tia_phase += TIA_AUDIO_REFERENCE_HZ / (double)s_sample_rate;
        while (s_tia_phase >= 1.0) {
            s_tia_phase -= 1.0;
            s_held_levels[0] = voice_output_level(&s_voices[0]);
            s_held_levels[1] = voice_output_level(&s_voices[1]);
            step_voice(&s_voices[0]);
            step_voice(&s_voices[1]);
        }
        {
            uint8_t mixed_level = (uint8_t)(s_held_levels[0] + s_held_levels[1]);
            if (mixed_level > 30) mixed_level = 30;
            samples[sample_index] =
                (int16_t)(s_mix_table[mixed_level] >> 1);
        }
    }

    /* Never let the queue grow without bound if the device stalls. */
    if (SDL_GetQueuedAudioSize(s_audio_device) >
        (Uint32)(s_sample_rate * (int)sizeof(int16_t) / 2))
        SDL_ClearQueuedAudio(s_audio_device);
    SDL_QueueAudio(s_audio_device, samples,
                   (Uint32)(sample_count * (int)sizeof(int16_t)));
}
