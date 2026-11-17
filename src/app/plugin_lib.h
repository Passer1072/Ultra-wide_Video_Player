/* Plugins in the project (add / remove / find, with undo) and the plugin library: .uwplugin files in
   <settings>/plugins - written by "保存到插件库", the assistant (save_plugin) or imported by the user. A .uwplugin
   is the JSON of one plugin (project_json.c plugin_to_json) with its code always included. */
#pragma once
#include "../project/project.h"

UwPlugin   *editor_plugin_find(const char *id, int *index);
UwPlugin   *editor_plugin_add(const UwPlugin *pl);           /* copies, gives it a new id; caller commits */
bool        editor_plugin_remove(const char *id);
UwPlugin   *editor_plugin_of_kind(const char *kind);         /* the first one in the project, or NULL */

char       *plugin_lib_dir(void);                            /* created; uw_free */
int         plugin_lib_list(const UwPlugin **out);           /* the library (reloaded at most every 2 s) */
void        plugin_lib_invalidate(void);
bool        plugin_lib_save(const UwPlugin *pl, char *path, size_t pathn, char *err, size_t errn);
bool        plugin_lib_read(const char *file, UwPlugin *out, char *err, size_t errn);   /* parses and compiles */
bool        plugin_lib_write(const UwPlugin *pl, const char *file, char *err, size_t errn);
