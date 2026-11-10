#define MA_NO_DECODING
#define MA_NO_ENCODING
#define MA_NO_GENERATION
#define MA_NO_RESOURCE_MANAGER
#define MA_NO_NODE_GRAPH
#define MA_NO_ENGINE
#define MINIAUDIO_IMPLEMENTATION
#include "miniaudio.h"

#include "audio_out.h"
#include "media.h"

static ma_context g_ctx;
static bool g_ctx_ok;
static ma_device g_dev;
static bool g_dev_ok;
static UwAudioRenderFn g_fn;
static void *g_user;
static char g_name[256];

static void data_cb(ma_device *dev, void *out, const void *in, ma_uint32 frames) {
    UW_UNUSED(dev); UW_UNUSED(in);
    f32 *o = (f32 *)out;
    memset(o, 0, sizeof(f32) * 2 * frames);
    if (g_fn) g_fn(g_user, o, (int)frames);
    /* soft clip to protect speakers when several sources overlap */
    for (ma_uint32 i = 0; i < frames * 2; i++) {
        f32 x = o[i];
        if (x > 1.0f) o[i] = 1.0f; else if (x < -1.0f) o[i] = -1.0f;
    }
}

static bool ensure_ctx(void) {
    if (g_ctx_ok) return true;
    ma_backend backends[] = { ma_backend_wasapi };
    g_ctx_ok = ma_context_init(backends, 1, NULL, &g_ctx) == MA_SUCCESS;
    return g_ctx_ok;
}

int audio_out_list(UwAudioDevice *out, int max) {
    if (!ensure_ctx()) return 0;
    ma_device_info *infos;
    ma_uint32 n;
    if (ma_context_get_devices(&g_ctx, &infos, &n, NULL, NULL) != MA_SUCCESS) return 0;
    int k = 0;
    for (ma_uint32 i = 0; i < n && k < max; i++, k++) {
        snprintf(out[k].name, sizeof out[k].name, "%s", infos[i].name);
        snprintf(out[k].id, sizeof out[k].id, "%s", infos[i].name);
        out[k].is_default = infos[i].isDefault != 0;
    }
    return k;
}

bool audio_out_start(UwAudioRenderFn fn, void *user, const char *device_name) {
    audio_out_stop();
    if (!ensure_ctx()) { UW_LOGW("audio: no WASAPI context"); return false; }
    g_fn = fn;
    g_user = user;
    ma_device_config cfg = ma_device_config_init(ma_device_type_playback);
    cfg.playback.format = ma_format_f32;
    cfg.playback.channels = UW_AUDIO_CHANNELS;
    cfg.sampleRate = UW_AUDIO_RATE;
    cfg.dataCallback = data_cb;
    cfg.periodSizeInMilliseconds = 10;
    cfg.periods = 3;
    cfg.performanceProfile = ma_performance_profile_low_latency;

    ma_device_id chosen;
    bool has_id = false;
    if (device_name && device_name[0]) {
        ma_device_info *infos;
        ma_uint32 n;
        if (ma_context_get_devices(&g_ctx, &infos, &n, NULL, NULL) == MA_SUCCESS) {
            for (ma_uint32 i = 0; i < n; i++)
                if (strcmp(infos[i].name, device_name) == 0) { chosen = infos[i].id; has_id = true; break; }
        }
    }
    if (has_id) cfg.playback.pDeviceID = &chosen;
    if (ma_device_init(&g_ctx, &cfg, &g_dev) != MA_SUCCESS) { UW_LOGW("audio: device init failed"); return false; }
    if (ma_device_start(&g_dev) != MA_SUCCESS) { ma_device_uninit(&g_dev); UW_LOGW("audio: device start failed"); return false; }
    g_dev_ok = true;
    snprintf(g_name, sizeof g_name, "%s", g_dev.playback.name);
    UW_LOGI("audio: %s, period %u frames x %u", g_name, g_dev.playback.internalPeriodSizeInFrames, g_dev.playback.internalPeriods);
    return true;
}

void audio_out_stop(void) {
    if (g_dev_ok) {
        ma_device_uninit(&g_dev);
        g_dev_ok = false;
    }
    g_fn = NULL;
}

bool audio_out_active(void) { return g_dev_ok; }

f64 audio_out_latency(void) {
    if (!g_dev_ok) return 0;
    f64 frames = (f64)g_dev.playback.internalPeriodSizeInFrames * (f64)g_dev.playback.internalPeriods;
    f64 rate = g_dev.playback.internalSampleRate ? (f64)g_dev.playback.internalSampleRate : UW_AUDIO_RATE;
    return frames / rate;
}

const char *audio_out_device_name(void) { return g_dev_ok ? g_name : ""; }
