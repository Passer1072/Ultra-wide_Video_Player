/* Exhibition (kiosk) mode: watchdog guardian, schedule, LAN remote control. */
#ifndef UW_KIOSK_H
#define UW_KIOSK_H

#include "../base/base.h"

int  kiosk_guardian(void);     /* --kiosk: restarts the player child on crashes */
int  kiosk_child(void);        /* --kiosk-child: the actual fullscreen player */

/* LAN remote (HTTP) */
bool remote_start(int port, const char *pin);
void remote_stop(void);
bool remote_running(void);
int  remote_port(void);
/* Best LAN IPv4 address of this machine ("192.168.x.y"), empty if none. */
void remote_lan_ip(char *out, size_t n);
/* Schedule override from the remote ("暂停计划"). */
void kiosk_set_schedule_override(bool on);
bool kiosk_schedule_override(void);

#endif
