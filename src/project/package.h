/*
 * .uwv single-file package:
 *   Header (64 B)  "UWV1" magic, version, flags
 *   Blobs          asset files stored verbatim, 4 KiB aligned
 *   Manifest       project JSON (UTF-8)
 *   TOC            JSON array of { id, offset, size, crc, name }
 *   Footer (32 B)  magic "UWVEND01", toc offset/size, manifest offset/size
 * Saving to the same file is incremental: unchanged blobs stay in place, new blobs are appended,
 * and the manifest/TOC/footer are rewritten at the tail. Compaction rewrites everything.
 */
#ifndef UW_PACKAGE_H
#define UW_PACKAGE_H

#include "project.h"

typedef struct UwPackage UwPackage;
typedef void (*PackageProgress)(void *user, f64 frac, const char *what);

UwPackage  *package_open(const char *path, char *err, size_t errn);
void        package_close(UwPackage *pk);
const char *package_path(UwPackage *pk);
const char *package_manifest(UwPackage *pk, size_t *len);
bool        package_has_blob(UwPackage *pk, const char *blob);
bool        package_read_blob(UwPackage *pk, const char *blob, void **data, size_t *size);
bool        package_blob_io(UwPackage *pk, const char *blob, UwMediaIo *io);
i64         package_garbage_bytes(UwPackage *pk);

/* Load a project from a package (asset blobs resolve through the package). */
UwProject  *package_load_project(UwPackage *pk, char *err, size_t errn);

/* Save `proj` to `path`. Assets come from their external src_path or from `src` (currently open package).
   Updates asset->blob/size/crc. When path == package_path(src), saving is incremental unless compact. */
bool        package_save(const char *path, UwProject *proj, UwPackage *src, bool compact, PackageProgress cb, void *user,
                         char *err, size_t errn);

/* After a successful package_save: a warning for the user ("" = none), e.g. assets saved without data because their
   files are gone. A missing file never fails the whole save. */
const char *package_save_warning(void);

/* Register a package as the global asset source for media/layers. */
void        package_set_asset_source(UwPackage *pk);

#endif
