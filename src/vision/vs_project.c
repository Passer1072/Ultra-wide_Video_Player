#include "vs_project.h"

#define WIN32_LEAN_AND_MEAN
#include <windows.h>

int vs_clips_from_project(const UwProject *p, const char *pkg_path, VsClip **out) {
    *out = NULL;
    for (size_t i = 0; i < uw_vec_len(p->clips); i++) {
        const UwClip *c = &p->clips[i];
        const UwAsset *a = project_find_asset(p, c->asset);
        if (!a || a->type == UW_ASSET_AUDIO || a->type == UW_ASSET_FONT || a->type == UW_ASSET_SCRIPT) continue;
        VsClip v;
        memset(&v, 0, sizeof v);
        if (a->blob && pkg_path && pkg_path[0]) {
            snprintf(v.path, sizeof v.path, "%s", pkg_path);
            snprintf(v.blob, sizeof v.blob, "%s", a->blob);
        } else if (a->src_path) {
            snprintf(v.path, sizeof v.path, "%s", a->src_path);
        } else continue;
        snprintf(v.name, sizeof v.name, "%s", a->name ? a->name : a->id);
        v.is_image = a->type == UW_ASSET_IMAGE || a->info.is_image;
        v.in = c->in;
        v.out = c->in + project_clip_duration(p, c);
        v.start = project_clip_start(p, (int)i);
        /* the part of the picture that is visible in the video frame (cover / custom crop the sides) */
        int fw = a->info.width ? a->info.width : a->img_w, fh = a->info.height ? a->info.height : a->img_h;
        if (a->info.rotation == 90 || a->info.rotation == 270) { int t = fw; fw = fh; fh = t; }
        if (fw > 0 && fh > 0) {
            UwRect R = project_clip_rect(p, c, fw, fh);
            UwRect F = (c->own_frame && c->frame[2] > 0.001f) ? R : project_video_frame(p);
            if (R.w > 1) {
                v.crop_l = UW_CLAMP((F.x - R.x) / R.w, 0.0f, 0.45f);
                v.crop_r = UW_CLAMP(((R.x + R.w) - (F.x + F.w)) / R.w, 0.0f, 0.45f);
            }
        }
        uw_vec_push(*out, v);
    }
    return (int)uw_vec_len(*out);
}

bool vs_clip_from_file(const char *path, VsClip *out) {
    memset(out, 0, sizeof *out);
    MediaInfo mi;
    memset(&mi, 0, sizeof mi);
    if (!media_probe(path, NULL, &mi) || !mi.has_video) return false;
    snprintf(out->path, sizeof out->path, "%s", path);
    snprintf(out->name, sizeof out->name, "%s", uw_path_filename(path));
    out->is_image = mi.is_image;
    out->in = 0;
    out->out = mi.duration > 0 ? mi.duration : 10.0;
    return true;
}

/* absolute, lower-case path: "a\b.mp4" and "E:\x\a\b.mp4" name the same file */
static void canonical_path(const char *p, char *out, size_t n) {
    wchar_t *w = uw_utf8_to_wide(p);
    wchar_t full[1024];
    DWORD k = GetFullPathNameW(w, (DWORD)UW_ARRAY_COUNT(full), full, NULL);
    uw_free(w);
    if (k == 0 || k >= UW_ARRAY_COUNT(full)) { snprintf(out, n, "%s", p); return; }
    CharLowerW(full);
    char *u = uw_wide_to_utf8(full);
    snprintf(out, n, "%s", u);
    uw_free(u);
}

void vs_cache_key(const VsClip *clips, int n, char out[17]) {
    u32 h1 = 2166136261u, h2 = 0x9E3779B9u;
    for (int i = 0; i < n; i++) {
        const VsClip *c = &clips[i];
        char buf[1600], path[1100];
        canonical_path(c->path, path, sizeof path);
        i64 size = c->blob[0] ? 0 : uw_file_size(c->path);
        snprintf(buf, sizeof buf, "%s|%s|%lld|%.3f|%.3f|%.3f|%.3f|%.3f", path, c->blob, (long long)size, c->in, c->out, c->start, c->crop_l, c->crop_r);
        h1 = uw_hash_bytes(buf, strlen(buf), h1);
        h2 = uw_crc32(h2, buf, strlen(buf));
    }
    snprintf(out, 17, "%08x%08x", h1, h2);
}

char *vs_cache_dir(const char *key) {
    char *base = uw_localappdata_dir();
    char *a = uw_path_join(base, "analysis");
    char *d = uw_path_join(a, key);
    uw_mkdirs(d);
    uw_free(base);
    uw_free(a);
    return d;
}
