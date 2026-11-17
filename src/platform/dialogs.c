#define COBJMACROS
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <shobjidl.h>
#include "dialogs.h"

static const char *k_video_ext[] = { ".mp4", ".mov", ".mkv", ".avi", ".wmv", ".m4v", ".webm", ".ts", ".mts", ".m2ts", ".flv", ".mpg", ".mpeg", NULL };
static const char *k_image_ext[] = { ".png", ".jpg", ".jpeg", ".bmp", ".gif", ".tga", ".webp", NULL };
static const char *k_audio_ext[] = { ".mp3", ".wav", ".aac", ".m4a", ".flac", ".ogg", ".wma", NULL };
static const char *k_font_ext[] = { ".ttf", ".otf", ".ttc", NULL };

static bool ext_in(const char *path, const char **list) {
    for (int i = 0; list[i]; i++) if (uw_str_ends_with_ci(path, list[i])) return true;
    return false;
}

bool uw_is_media_ext(const char *path, UwFileKind kind) {
    switch (kind) {
    case UW_FILES_VIDEO: return ext_in(path, k_video_ext);
    case UW_FILES_IMAGE: return ext_in(path, k_image_ext);
    case UW_FILES_AUDIO: return ext_in(path, k_audio_ext);
    case UW_FILES_FONT: return ext_in(path, k_font_ext);
    case UW_FILES_MEDIA: return ext_in(path, k_video_ext) || ext_in(path, k_image_ext) || ext_in(path, k_audio_ext) || ext_in(path, k_font_ext);
    case UW_FILES_PROJECT: return uw_str_ends_with_ci(path, ".uwv") || uw_str_ends_with_ci(path, ".json");
    case UW_FILES_PLAYABLE: return uw_str_ends_with_ci(path, ".uwv") || ext_in(path, k_video_ext);
    case UW_FILES_SCRIPT: return uw_str_ends_with_ci(path, ".lua");
    case UW_FILES_PLUGIN: return uw_str_ends_with_ci(path, ".uwplugin") || uw_str_ends_with_ci(path, ".json");
    default: return true;
    }
}

static void set_filters(IFileDialog *d, UwFileKind kind) {
    COMDLG_FILTERSPEC media[] = {
        { L"全部媒体", L"*.mp4;*.mov;*.mkv;*.avi;*.wmv;*.m4v;*.webm;*.ts;*.mts;*.m2ts;*.flv;*.mpg;*.png;*.jpg;*.jpeg;*.bmp;*.gif;*.webp;*.mp3;*.wav;*.aac;*.m4a;*.flac;*.ogg;*.ttf;*.otf;*.ttc" },
        { L"视频", L"*.mp4;*.mov;*.mkv;*.avi;*.wmv;*.m4v;*.webm;*.ts;*.mts;*.m2ts;*.flv;*.mpg" },
        { L"图片", L"*.png;*.jpg;*.jpeg;*.bmp;*.gif;*.webp" },
        { L"音频", L"*.mp3;*.wav;*.aac;*.m4a;*.flac;*.ogg" },
        { L"字体", L"*.ttf;*.otf;*.ttc" },
        { L"所有文件", L"*.*" },
    };
    COMDLG_FILTERSPEC project[] = { { L"超宽幕项目 (*.uwv)", L"*.uwv" }, { L"项目 JSON", L"*.json" }, { L"所有文件", L"*.*" } };
    COMDLG_FILTERSPEC exp[] = { { L"MP4 视频 (*.mp4)", L"*.mp4" } };
    switch (kind) {
    case UW_FILES_PROJECT: IFileDialog_SetFileTypes(d, 3, project); IFileDialog_SetDefaultExtension(d, L"uwv"); break;
    case UW_FILES_EXPORT: IFileDialog_SetFileTypes(d, 1, exp); IFileDialog_SetDefaultExtension(d, L"mp4"); break;
    case UW_FILES_EXPORT_MOV: { COMDLG_FILTERSPEC f[1] = { { L"QuickTime 视频 (*.mov)", L"*.mov" } }; IFileDialog_SetFileTypes(d, 1, f); IFileDialog_SetDefaultExtension(d, L"mov"); break; }
    case UW_FILES_EXPORT_MKV: { COMDLG_FILTERSPEC f[1] = { { L"Matroska 视频 (*.mkv)", L"*.mkv" } }; IFileDialog_SetFileTypes(d, 1, f); IFileDialog_SetDefaultExtension(d, L"mkv"); break; }
    case UW_FILES_EXPORT_WEBM: { COMDLG_FILTERSPEC f[1] = { { L"WebM 视频 (*.webm)", L"*.webm" } }; IFileDialog_SetFileTypes(d, 1, f); IFileDialog_SetDefaultExtension(d, L"webm"); break; }
    case UW_FILES_VENUE: { COMDLG_FILTERSPEC f[2] = { { L"场地配置 (*.uwvenue)", L"*.uwvenue" }, { L"所有文件", L"*.*" } }; IFileDialog_SetFileTypes(d, 2, f); IFileDialog_SetDefaultExtension(d, L"uwvenue"); break; }
    case UW_FILES_TEMPLATE: { COMDLG_FILTERSPEC f[2] = { { L"超宽幕模板 (*.uwtpl)", L"*.uwtpl" }, { L"所有文件", L"*.*" } }; IFileDialog_SetFileTypes(d, 2, f); IFileDialog_SetDefaultExtension(d, L"uwtpl"); break; }
    case UW_FILES_VIDEO: IFileDialog_SetFileTypes(d, 2, &media[1]); break;
    case UW_FILES_PLAYABLE: {
        COMDLG_FILTERSPEC f[3] = { { L"超宽幕项目和视频", L"*.uwv;*.mp4;*.mov;*.mkv;*.avi;*.wmv;*.m4v;*.webm;*.ts;*.mts;*.m2ts;*.flv;*.mpg" }, { L"超宽幕项目 (*.uwv)", L"*.uwv" }, media[5] };
        IFileDialog_SetFileTypes(d, 3, f);
        break;
    }
    case UW_FILES_SCRIPT: { COMDLG_FILTERSPEC f[2] = { { L"互动脚本 (*.lua)", L"*.lua" }, media[5] }; IFileDialog_SetFileTypes(d, 2, f); IFileDialog_SetDefaultExtension(d, L"lua"); break; }
    case UW_FILES_PLUGIN: { COMDLG_FILTERSPEC f[2] = { { L"超宽幕插件 (*.uwplugin)", L"*.uwplugin;*.json" }, media[5] }; IFileDialog_SetFileTypes(d, 2, f); IFileDialog_SetDefaultExtension(d, L"uwplugin"); break; }
    case UW_FILES_IMAGE: { COMDLG_FILTERSPEC f[2] = { media[2], media[5] }; IFileDialog_SetFileTypes(d, 2, f); break; }
    case UW_FILES_AUDIO: { COMDLG_FILTERSPEC f[2] = { media[3], media[5] }; IFileDialog_SetFileTypes(d, 2, f); break; }
    case UW_FILES_FONT: { COMDLG_FILTERSPEC f[2] = { media[4], media[5] }; IFileDialog_SetFileTypes(d, 2, f); break; }
    case UW_FILES_ANY: IFileDialog_SetFileTypes(d, 1, &media[5]); break;
    default: IFileDialog_SetFileTypes(d, 6, media); break;
    }
}

static char *item_path(IShellItem *it) {
    PWSTR w = NULL;
    char *out = NULL;
    if (SUCCEEDED(IShellItem_GetDisplayName(it, SIGDN_FILESYSPATH, &w)) && w) {
        out = uw_wide_to_utf8(w);
        CoTaskMemFree(w);
    }
    return out;
}

char **uw_dialog_open(void *owner, const char *title, UwFileKind kind, bool multi) {
    IFileOpenDialog *d = NULL;
    if (FAILED(CoCreateInstance(&CLSID_FileOpenDialog, NULL, CLSCTX_INPROC_SERVER, &IID_IFileOpenDialog, (void **)&d))) return NULL;
    FILEOPENDIALOGOPTIONS opts;
    IFileOpenDialog_GetOptions(d, &opts);
    opts |= FOS_FORCEFILESYSTEM | FOS_FILEMUSTEXIST;
    if (multi) opts |= FOS_ALLOWMULTISELECT;
    IFileOpenDialog_SetOptions(d, opts);
    set_filters((IFileDialog *)d, kind);
    if (title) { wchar_t *t = uw_utf8_to_wide(title); IFileOpenDialog_SetTitle(d, t); uw_free(t); }
    char **out = NULL;
    if (SUCCEEDED(IFileOpenDialog_Show(d, (HWND)owner))) {
        IShellItemArray *arr = NULL;
        if (SUCCEEDED(IFileOpenDialog_GetResults(d, &arr))) {
            DWORD n = 0;
            IShellItemArray_GetCount(arr, &n);
            for (DWORD i = 0; i < n; i++) {
                IShellItem *it = NULL;
                if (SUCCEEDED(IShellItemArray_GetItemAt(arr, i, &it))) {
                    char *p = item_path(it);
                    if (p) uw_vec_push(out, p);
                    IShellItem_Release(it);
                }
            }
            IShellItemArray_Release(arr);
        }
    }
    IFileOpenDialog_Release(d);
    return out;
}

char *uw_dialog_save(void *owner, const char *title, UwFileKind kind, const char *default_name) {
    IFileSaveDialog *d = NULL;
    if (FAILED(CoCreateInstance(&CLSID_FileSaveDialog, NULL, CLSCTX_INPROC_SERVER, &IID_IFileSaveDialog, (void **)&d))) return NULL;
    FILEOPENDIALOGOPTIONS opts;
    IFileSaveDialog_GetOptions(d, &opts);
    IFileSaveDialog_SetOptions(d, opts | FOS_FORCEFILESYSTEM | FOS_OVERWRITEPROMPT);
    set_filters((IFileDialog *)d, kind);
    if (title) { wchar_t *t = uw_utf8_to_wide(title); IFileSaveDialog_SetTitle(d, t); uw_free(t); }
    if (default_name) { wchar_t *n = uw_utf8_to_wide(default_name); IFileSaveDialog_SetFileName(d, n); uw_free(n); }
    char *out = NULL;
    if (SUCCEEDED(IFileSaveDialog_Show(d, (HWND)owner))) {
        IShellItem *it = NULL;
        if (SUCCEEDED(IFileSaveDialog_GetResult(d, &it))) {
            out = item_path(it);
            IShellItem_Release(it);
        }
    }
    IFileSaveDialog_Release(d);
    return out;
}

char *uw_dialog_folder(void *owner, const char *title) {
    IFileOpenDialog *d = NULL;
    if (FAILED(CoCreateInstance(&CLSID_FileOpenDialog, NULL, CLSCTX_INPROC_SERVER, &IID_IFileOpenDialog, (void **)&d))) return NULL;
    FILEOPENDIALOGOPTIONS opts;
    IFileOpenDialog_GetOptions(d, &opts);
    IFileOpenDialog_SetOptions(d, opts | FOS_PICKFOLDERS | FOS_FORCEFILESYSTEM);
    if (title) { wchar_t *t = uw_utf8_to_wide(title); IFileOpenDialog_SetTitle(d, t); uw_free(t); }
    char *out = NULL;
    if (SUCCEEDED(IFileOpenDialog_Show(d, (HWND)owner))) {
        IShellItem *it = NULL;
        if (SUCCEEDED(IFileOpenDialog_GetResult(d, &it))) {
            out = item_path(it);
            IShellItem_Release(it);
        }
    }
    IFileOpenDialog_Release(d);
    return out;
}

void uw_free_paths(char **paths) {
    for (size_t i = 0; i < uw_vec_len(paths); i++) uw_free(paths[i]);
    uw_vec_free(paths);
}
