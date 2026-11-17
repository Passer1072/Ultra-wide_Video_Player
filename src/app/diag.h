#ifndef UW_DIAG_H
#define UW_DIAG_H
#include "../project/project.h"
void diag_sysinfo(void);
/* Unhandled crash -> %LOCALAPPDATA%\UltraWall\logs\crash_<time>.dmp (minidump) + a log line. */
void diag_install_crash_handler(void);
int  diag_bench(UwProject *proj, int frames);
int  diag_playtest(UwProject *proj, f64 seek_t, f64 seconds);   /* --play-test: does playback start after a seek / pause? */
#endif
