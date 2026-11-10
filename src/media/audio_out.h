/* Audio output device (miniaudio / WASAPI shared mode), 48 kHz stereo float. */
#ifndef UW_AUDIO_OUT_H
#define UW_AUDIO_OUT_H

#include "../base/base.h"

typedef void (*UwAudioRenderFn)(void *user, f32 *out, int frames);   /* out is zeroed */

typedef struct UwAudioDevice { char name[256]; char id[512]; bool is_default; } UwAudioDevice;

bool audio_out_start(UwAudioRenderFn fn, void *user, const char *device_name /* NULL = default */);
void audio_out_stop(void);
bool audio_out_active(void);
f64  audio_out_latency(void);          /* seconds between mixing and hearing */
int  audio_out_list(UwAudioDevice *out, int max);
const char *audio_out_device_name(void);

#endif
