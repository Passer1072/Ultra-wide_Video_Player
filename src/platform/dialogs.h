/* Native file dialogs (IFileOpenDialog / IFileSaveDialog) and message boxes. */
#ifndef UW_DIALOGS_H
#define UW_DIALOGS_H

#include "../base/base.h"

typedef enum UwFileKind { UW_FILES_MEDIA, UW_FILES_VIDEO, UW_FILES_IMAGE, UW_FILES_AUDIO, UW_FILES_FONT, UW_FILES_PROJECT, UW_FILES_EXPORT, UW_FILES_ANY,
                         UW_FILES_VENUE, UW_FILES_EXPORT_MOV, UW_FILES_EXPORT_MKV, UW_FILES_EXPORT_WEBM, UW_FILES_TEMPLATE,
                         UW_FILES_PLAYABLE /* .uwv projects and plain videos (play mode) */, UW_FILES_SCRIPT /* .lua */,
                         UW_FILES_PLUGIN /* .uwplugin */ } UwFileKind;

/* Returns a vec of UTF-8 paths (free each + uw_vec_free), NULL if cancelled. */
char **uw_dialog_open(void *owner_hwnd, const char *title, UwFileKind kind, bool multi);
/* Returns a heap path or NULL. default_name may be NULL. */
char  *uw_dialog_save(void *owner_hwnd, const char *title, UwFileKind kind, const char *default_name);
char  *uw_dialog_folder(void *owner_hwnd, const char *title);
void   uw_free_paths(char **paths);
bool   uw_is_media_ext(const char *path, UwFileKind kind);

#endif
