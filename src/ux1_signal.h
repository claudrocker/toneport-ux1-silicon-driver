// Playback signal core: tone, click train, fade envelope, frame encoding.
// Samples are doubles in [-1, 1]. Portable: no OS dependencies.
#ifndef UX1_SIGNAL_H
#define UX1_SIGNAL_H

#include <stdint.h>

#define UX1_MAX_CLICKS 256  // 60 s at one click every 250 ms, plus margin

// Peak amplitude for a level in dBFS, rounded down to the 16-bit grid so that
// encoding can never round a sample above the requested level.
double ux1_level_amplitude(double dbfs);

typedef struct {
    double phase, step;  // in cycles
    double amp;
} ux1_tone;

void ux1_tone_init(ux1_tone *t, double hz, uint32_t rate, double amp);
double ux1_tone_next(ux1_tone *t);

// One raised-cosine pulse of about 1 ms every 250 ms. The first pulse comes
// after 250 ms of silence, which leaves room to measure the noise floor.
typedef struct {
    uint32_t period, width;  // frames
    double amp;
    uint64_t pos;
    uint64_t onsets[UX1_MAX_CLICKS];  // frame index where each pulse starts
    int count;
} ux1_clicks;

uint32_t ux1_click_period(uint32_t rate);
uint32_t ux1_click_width(uint32_t rate);
void ux1_clicks_init(ux1_clicks *c, uint32_t rate, double amp);
double ux1_clicks_next(ux1_clicks *c);

// Gain envelope: silence before `start`, 20 ms raised-cosine fade in, and a
// 20 ms fade out that ends at frame `total` or begins at ux1_env_release().
typedef struct {
    uint64_t pos, start, total, fade;
    int releasing;
    uint64_t release_pos;
} ux1_env;

void ux1_env_init(ux1_env *e, uint32_t rate, uint64_t start, uint64_t total);
void ux1_env_release(ux1_env *e);
int ux1_env_done(const ux1_env *e);
double ux1_env_next(ux1_env *e);

// Encodes one stereo frame as LE 16-bit or packed 24-bit, clamped to full scale.
void ux1_encode_frame(uint8_t *out, double left, double right, int bytes_per_sample);

#endif
