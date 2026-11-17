/* Speech in a video's sound track -> timed text, on this PC (SenseVoice-Small + silero VAD through the sherpa-onnx C API;
   local "语音识别" component). The audio never leaves the computer; only the text goes into the vision prompt.
   Everything degrades to "no speech text" when the component or the runtime is missing. */
#ifndef UW_ASR_H
#define UW_ASR_H

#include "../base/base.h"

#define ASR_RATE 16000

typedef struct AsrSeg {
    f64  t0, t1;                /* seconds on the analysed timeline */
    char *text;
    char lang[8];               /* zh / en / ja / ko / yue */
    char emotion[16];           /* NEUTRAL / HAPPY / SAD / ANGRY ... (lower-case) */
    char event[16];             /* speech / bgm / applause / laughter ... (lower-case) */
} AsrSeg;

typedef struct AsrResult {
    AsrSeg *segs;               /* vec, by time; only segments with words */
    f64  audio_seconds, speech_seconds, seconds;   /* length of the sound track, speech found in it, time it took */
    int  nchars;                /* characters of text */
    char language[8];           /* the language most of the speech is in */
    int  n_bgm, n_applause, n_laughter;            /* voiced segments tagged with these events */
} AsrResult;

typedef void (*AsrProgress)(void *user, f32 frac);

bool       asr_available(char *why, size_t n);         /* component installed and the runtime loads */
/* pcm: 16 kHz mono float. NULL + err on failure or cancel. One run at a time (serialised). */
AsrResult *asr_run(const f32 *pcm, size_t n, AsrProgress cb, void *user, volatile long *cancel, char *err, size_t errn);
void       asr_free(AsrResult *r);
char      *asr_to_json(const AsrResult *r);            /* uw_alloc'ed */
AsrResult *asr_from_json(const char *json, size_t n);
/* "[m:ss] text" lines for a prompt, at most about max_chars characters (evenly thinned when longer, both ends kept). */
char      *asr_prompt_text(const AsrResult *r, int max_chars);

#endif
