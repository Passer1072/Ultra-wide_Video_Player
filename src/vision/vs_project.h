/* Project glue for the video analysis: the playlist as VsClip snapshots, a cache key, the cache folder. */
#ifndef UW_VS_PROJECT_H
#define UW_VS_PROJECT_H

#include "video_scan.h"
#include "../project/project.h"

/* Playlist (V1) clips that have a picture, in timeline order. pkg_path = the open .uwv (for embedded media). */
int   vs_clips_from_project(const UwProject *p, const char *pkg_path, VsClip **out);
/* A single media file (command line). */
bool  vs_clip_from_file(const char *path, VsClip *out);
/* Stable key of what would be analysed (media identity, ranges, crops) - names the cache folder. */
void  vs_cache_key(const VsClip *clips, int n, char out[17]);
/* %LOCALAPPDATA%\UltraWall\analysis\<key> (created). uw_alloc'ed. */
char *vs_cache_dir(const char *key);

#endif
