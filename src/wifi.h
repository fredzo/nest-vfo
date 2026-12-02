#ifndef NEST_WIFI_H
#define NEST_WIFI_H

#include "ui.h"
#include <dbus/dbus.h>

typedef enum { WIFI_IDLE, WIFI_REFRESH, WIFI_SCAN, WIFI_LIST, WIFI_CONNECT, WIFI_VERIFY } WifiJob;

typedef struct {
    DBusConnection *bus;
    DBusPendingCall *pending;
    Ui *ui;
    WifiJob job;
    int failed;
    int64_t deadline;
    char target[128];
} Wifi;

int wifi_open(Wifi *wifi, Ui *ui);
void wifi_close(Wifi *wifi);
unsigned wifi_start(Wifi *wifi, Ui *ui, unsigned action, int64_t now);
unsigned wifi_poll(Wifi *wifi, Ui *ui, int64_t now);
void wifi_cancel(Wifi *wifi, Ui *ui);

#endif
