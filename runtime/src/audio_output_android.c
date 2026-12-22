#if defined(ANDROID_AOT_RENDER) && !defined(NO_GRAPHICS)
#include <SDL3/SDL.h>
#include <audio/audio.h>
#include <swf.h>

enum {
    AUDIO_RATE = 44100,
    AUDIO_CHANNELS = 2,
    AUDIO_QUANTUM = 512,
    AUDIO_MIN_LEAD = 4096,
    AUDIO_MAX_LEAD = 8192,
    AUDIO_LOW_WATER = 512,
    AUDIO_FRAME_BYTES = AUDIO_CHANNELS * sizeof(float),
};
static AudioContext *mixer;
static SDL_AudioStream *output;
static int suspended, lead_frames;
static Uint64 last_pump, last_gap;

static int refill(int frames)
{
    float pcm[AUDIO_QUANTUM * AUDIO_CHANNELS];
    while (frames > 0) {
        int n = frames < AUDIO_QUANTUM ? frames : AUDIO_QUANTUM;
        audio_mix(mixer, pcm, (size_t)n, AUDIO_CHANNELS, AUDIO_RATE);
        if (!SDL_PutAudioStreamData(output, pcm, n * AUDIO_FRAME_BYTES)) return 0;
        frames -= n;
    }
    return 1;
}

void audio_output_init(SWFAppContext *app)
{
    if (output || !app || !app->audio_ctx || !SDL_InitSubSystem(SDL_INIT_AUDIO)) return;
    const SDL_AudioSpec spec = { SDL_AUDIO_F32, AUDIO_CHANNELS, AUDIO_RATE };
    output = SDL_OpenAudioDeviceStream(SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK, &spec, NULL, NULL);
    mixer = (AudioContext *)app->audio_ctx;
    lead_frames = AUDIO_MIN_LEAD;
    last_pump = last_gap = 0;
    suspended = 0;
    // SDL opens paused. Prime before allowing the real device to consume samples.
    if (!output || !refill(lead_frames) || !SDL_ResumeAudioStreamDevice(output)) {
        fprintf(stderr, "[DC-AUDIO] init FAILED output=%p err=%s\n", (void*)output, SDL_GetError());
        if (output) SDL_DestroyAudioStream(output);
        output = NULL;
        mixer = NULL;
        SDL_QuitSubSystem(SDL_INIT_AUDIO);
    } else {
        fprintf(stderr, "[DC-AUDIO] init OK rate=%d ch=%d\n", AUDIO_RATE, AUDIO_CHANNELS);
    }
}

void audio_output_android_suspend(int value)
{
    if (!output || suspended == value) return;
    if (value) {
        suspended = 1;
        SDL_PauseAudioStreamDevice(output);
        SDL_ClearAudioStream(output);
    } else {
        lead_frames = AUDIO_MIN_LEAD;
        last_pump = last_gap = 0;
        if (!refill(lead_frames)) SDL_ClearAudioStream(output);
        suspended = 0;
        SDL_ResumeAudioStreamDevice(output);
    }
}

void audio_output_android_pump(void)
{
    if (!output || !mixer || suspended) return;
    int queued = SDL_GetAudioStreamQueued(output);
    if (queued < 0) return;
    queued /= AUDIO_FRAME_BYTES;
    const Uint64 now = SDL_GetTicksNS();
    const Uint64 gap = last_pump ? now - last_pump : 0;
    last_pump = now;
    // The mixer stays on the AVM2 thread. Increase the buffered lead only
    // when a long render/VM hitch nearly drained it; avoid permanent lag.
    if (queued < AUDIO_LOW_WATER && gap > 40000000ULL) {
        last_gap = now;
        if (lead_frames < AUDIO_MAX_LEAD) lead_frames += 1024;
    } else if (last_gap && now - last_gap > 5000000000ULL) {
        if (lead_frames > AUDIO_MIN_LEAD) lead_frames -= 1024;
        last_gap = lead_frames > AUDIO_MIN_LEAD ? now : 0;
    }
    refill(lead_frames - queued);
}

void audio_output_shutdown(void)
{
    if (!output) return;
    SDL_DestroyAudioStream(output);
    output = NULL;
    mixer = NULL;
    SDL_QuitSubSystem(SDL_INIT_AUDIO);
}
#endif
