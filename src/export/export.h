/* Offline export of the composed ultra-wide canvas to an MP4 file (HEVC / AV1 + AAC). */
#ifndef UW_EXPORT_H
#define UW_EXPORT_H

#include "../project/project.h"

/* Container follows the file extension: .mp4 / .mov / .mkv / .webm */
typedef enum UwExportCodec { UW_EXP_HEVC, UW_EXP_AV1, UW_EXP_H264, UW_EXP_PRORES, UW_EXP_VP9, UW_EXP_CODEC_COUNT } UwExportCodec;

typedef struct ExportOptions {
    char path[260];
    int  fps;             /* 25 / 30 / 50 / 60 */
    int  width, height;   /* output size; 0 = canvas size */
    int  bitrate_mbps;    /* 0 = automatic */
    int  codec;           /* UwExportCodec */
    f64  start, end;      /* timeline range; end <= start = whole timeline (one pass) */
    bool audio;
    bool warp;            /* bake the corner correction into the picture (for other players on the same walls) */
} ExportOptions;

typedef struct ExportJob ExportJob;

ExportJob  *export_start(UwProject *proj, const ExportOptions *o, char *err, size_t errn);
/* Render/encode for up to `budget_s` seconds. Returns false when finished (check export_failed). */
bool        export_step(ExportJob *j, f64 budget_s);
f32         export_progress(ExportJob *j);
const char *export_status(ExportJob *j);
bool        export_failed(ExportJob *j);
const char *export_error(ExportJob *j);
f64         export_eta(ExportJob *j);              /* seconds remaining (estimate) */
void        export_cancel(ExportJob *j);
void        export_free(ExportJob *j);

/* Blocking export (CLI). */
int         export_run_blocking(UwProject *proj, const ExportOptions *o);

#endif
