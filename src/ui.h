#ifndef NEST_UI_H
#define NEST_UI_H

#include "vfo.h"

#define UI_LONG_PRESS_MS 1000
#define UI_NETWORK_MAX 12
#define UI_SLEEP_COUNT 7
#define UI_BRIGHTNESS_COUNT 5
#define UI_PEAK_HOLD_MS 5000
#define UI_METER_RISE_MS 40
#define UI_METER_FALL_DB_S 30
#define UI_RECTS 16

typedef struct { int x, y, width, height; } UiRect;

// Radio details pushed by the TCI server; -1 / 0 / NAN / "" mean unknown.
typedef struct {
    char model[24], mode[8];
    char vfo;
    int transmitting, squelch_open, filter, filter_width, split, tuner, drive, tx_valid;
    double power, swr, alc, compression, current;
} Radio;

void radio_reset(Radio *radio);

typedef enum {
    UI_VFO, UI_SETTINGS, UI_DISPLAY, UI_SLEEP, UI_BRIGHTNESS, UI_NETWORK,
    UI_WIFI_LIST, UI_PASSWORD, UI_BUSY, UI_INFO, UI_REBOOT, UI_MESSAGE
} UiScreen;

enum {
    UI_REDRAW = 1, UI_SAVE_VFO = 2, UI_SAVE_SETTINGS = 4, UI_LIGHT = 8,
    UI_SCAN = 16, UI_CONNECT = 32, UI_REFRESH = 64, UI_RESTART = 128,
    UI_CANCEL = 256
};

typedef struct {
    char name[33];
    char service[128];
    int secured;
} UiNetwork;

typedef struct {
    UiScreen screen;
    unsigned selected, sleep_index, brightness_index;
    int asleep, pressed, long_handled, wake_press;
    int64_t last_activity, pressed_at, wake_ring_until, ring_remainder;
    UiNetwork networks[UI_NETWORK_MAX];
    unsigned network_count, network_selected;
    char password[64];
    unsigned password_length;
    char ssid[33], address[40], hostname[40], kernel[40], message[80];
    char tci_status[12];
    Radio radio;
    int meter_valid, meter_dbm, meter_peak_valid;
    double meter, meter_peak, meter_display;
    int64_t meter_peak_at, meter_display_at;
} Ui;

extern const unsigned ui_sleep_seconds[UI_SLEEP_COUNT];
extern const unsigned ui_brightness[UI_BRIGHTNESS_COUNT];

void ui_init(Ui *ui, int64_t now);
int ui_restore(Ui *ui, unsigned seconds, unsigned brightness);
unsigned ui_turn(Ui *ui, Vfo *vfo, int32_t counts, int64_t now);
unsigned ui_button(Ui *ui, Vfo *vfo, int value, int64_t now);
unsigned ui_tick(Ui *ui, int64_t now);
void ui_meter(Ui *ui, int valid, int dbm, double value, int64_t now);
int ui_ring_tx(const Ui *ui);
double ui_ring_target(const Ui *ui);
void ui_signal_text(double dbm, char text[12]);
void ui_drop_input(Ui *ui, Vfo *vfo);
void ui_clear_password(Ui *ui);
void ui_message(Ui *ui, const char *message);
unsigned ui_item_count(const Ui *ui);
const char *ui_title(const Ui *ui);
void ui_item_text(const Ui *ui, unsigned index, char text[40]);
unsigned ui_render(const Ui *ui, const Vfo *vfo, uint32_t *pixels, UiRect rects[UI_RECTS]);

#endif
