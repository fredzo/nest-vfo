#include "ui.h"

#include <math.h>
#include <stdio.h>
#include <string.h>

const unsigned ui_sleep_seconds[UI_SLEEP_COUNT] = {0, 15, 30, 60, 120, 300, 600};
const unsigned ui_brightness[UI_BRIGHTNESS_COUNT] = {200, 450, 900, 1400, 2047};

void ui_clear_password(Ui *ui) {
    volatile char *p = ui->password;
    for (unsigned i = 0; i < sizeof ui->password; i++)
        p[i] = 0;
    ui->password_length = 0;
}

void radio_reset(Radio *radio) {
    *radio = (Radio){.squelch_open = -1, .filter = -1, .filter_width = -1, .split = -1, .tuner = -1,
                     .drive = -1, .power = NAN, .swr = NAN, .alc = NAN, .compression = NAN, .current = NAN};
}

void ui_init(Ui *ui, int64_t now) {
    *ui = (Ui){.sleep_index = 2, .brightness_index = 2, .last_activity = now};
    radio_reset(&ui->radio);
    snprintf(ui->ssid, sizeof ui->ssid, "Not connected");
    snprintf(ui->address, sizeof ui->address, "No IPv4 address");
    snprintf(ui->tci_status, sizeof ui->tci_status, "DISABLED");
}

int ui_restore(Ui *ui, unsigned seconds, unsigned brightness) {
    unsigned sleep = 0, light = 0;
    while (sleep < UI_SLEEP_COUNT && ui_sleep_seconds[sleep] != seconds)
        sleep++;
    while (light < UI_BRIGHTNESS_COUNT && ui_brightness[light] != brightness)
        light++;
    if (sleep == UI_SLEEP_COUNT || light == UI_BRIGHTNESS_COUNT)
        return -1;
    ui->sleep_index = sleep;
    ui->brightness_index = light;
    return 0;
}

static void screen(Ui *ui, Vfo *vfo, UiScreen next, unsigned selected) {
    ui->screen = next;
    ui->selected = selected;
    ui->ring_remainder = 0;
    vfo->ring_remainder = 0;
}

void ui_message(Ui *ui, const char *message) {
    ui_clear_password(ui);
    snprintf(ui->message, sizeof ui->message, "%s", message);
    ui->screen = UI_MESSAGE;
    ui->selected = 0;
    ui->ring_remainder = 0;
}

unsigned ui_item_count(const Ui *ui) {
    switch (ui->screen) {
        case UI_SETTINGS: return 5;
        case UI_DISPLAY: return 3;
        case UI_SLEEP: return UI_SLEEP_COUNT;
        case UI_BRIGHTNESS: return UI_BRIGHTNESS_COUNT;
        case UI_NETWORK: return 2;
        case UI_WIFI_LIST: return ui->network_count + 1;
        case UI_PASSWORD: return 98;
        case UI_REBOOT: return 2;
        case UI_INFO: case UI_MESSAGE: return 1;
        default: return 0;
    }
}

const char *ui_title(const Ui *ui) {
    static const char *titles[] = {
        "VFO", "SETTINGS", "DISPLAY", "SLEEP AFTER", "BRIGHTNESS", "WI-FI",
        "NETWORKS", "WI-FI PASSWORD", "WI-FI", "SYSTEM INFO", "RESTART NEST?", "STATUS"
    };
    return titles[ui->screen];
}

void ui_item_text(const Ui *ui, unsigned index, char text[40]) {
    const char *label = "";
    switch (ui->screen) {
        case UI_SETTINGS: {
            static const char *items[] = {"Display", "Wi-Fi", "System info", "Restart", "Back to VFO"};
            label = items[index];
            break;
        }
        case UI_DISPLAY: {
            static const char *items[] = {"Sleep timeout", "Brightness", "Back"};
            label = items[index];
            break;
        }
        case UI_SLEEP:
            if (index == 0) label = "Never";
            else {
                unsigned seconds = ui_sleep_seconds[index];
                snprintf(text, 40, seconds < 60 ? "%u seconds" : "%u minutes",
                         seconds < 60 ? seconds : seconds / 60);
                return;
            }
            break;
        case UI_BRIGHTNESS:
            snprintf(text, 40, "%u%%", ui_brightness[index] * 100 / 2047);
            return;
        case UI_NETWORK: label = index == 0 ? "Change network" : "Back"; break;
        case UI_WIFI_LIST:
            if (index == ui->network_count) label = "Back";
            else {
                snprintf(text, 40, "%.24s%s", ui->networks[index].name,
                         ui->networks[index].secured ? " *" : "");
                return;
            }
            break;
        case UI_PASSWORD:
            if (index < 95) {
                if (index == 0) label = "[space]";
                else {
                    snprintf(text, 40, "[ %c ]", (char)(32 + index));
                    return;
                }
            } else label = index == 95 ? "Delete" : index == 96 ? "Connect" : "Cancel";
            break;
        case UI_REBOOT: label = index == 0 ? "Cancel" : "Yes, restart"; break;
        case UI_INFO: case UI_MESSAGE: label = "Back"; break;
        default: break;
    }
    snprintf(text, 40, "%s", label);
}

unsigned ui_turn(Ui *ui, Vfo *vfo, int32_t counts, int64_t now) {
    if (!counts)
        return 0;
    ui->last_activity = now;
    if (ui->asleep || (ui->wake_ring_until && now < ui->wake_ring_until)) {
        ui->asleep = 0;
        ui->wake_ring_until = now + 250;
        ui->ring_remainder = vfo->ring_remainder = 0;
        return UI_REDRAW | UI_LIGHT;
    }
    ui->wake_ring_until = 0;
    if (ui->screen == UI_VFO)
        return vfo_turn(vfo, counts, 120) > 0 ? UI_REDRAW | UI_SAVE_VFO : 0;
    unsigned count = ui_item_count(ui);
    if (!count)
        return 0;
    ui->ring_remainder -= (int64_t)counts;
    int64_t steps = ui->ring_remainder / 120;
    ui->ring_remainder %= 120;
    int64_t next = ((int64_t)ui->selected + steps) % count;
    if (next < 0)
        next += count;
    ui->selected = (unsigned)next;
    return steps ? UI_REDRAW : 0;
}

static unsigned click(Ui *ui, Vfo *vfo) {
    switch (ui->screen) {
        case UI_VFO:
            vfo_click(vfo);
            return UI_REDRAW | UI_SAVE_VFO;
        case UI_SETTINGS:
            switch (ui->selected) {
                case 0: screen(ui, vfo, UI_DISPLAY, 0); break;
                case 1: screen(ui, vfo, UI_NETWORK, 0); return UI_REDRAW | UI_REFRESH;
                case 2: screen(ui, vfo, UI_INFO, 0); return UI_REDRAW | UI_REFRESH;
                case 3: screen(ui, vfo, UI_REBOOT, 0); break;
                default: screen(ui, vfo, UI_VFO, 0); break;
            }
            break;
        case UI_DISPLAY:
            if (ui->selected == 0) screen(ui, vfo, UI_SLEEP, ui->sleep_index);
            else if (ui->selected == 1) screen(ui, vfo, UI_BRIGHTNESS, ui->brightness_index);
            else screen(ui, vfo, UI_SETTINGS, 0);
            break;
        case UI_SLEEP:
            ui->sleep_index = ui->selected;
            screen(ui, vfo, UI_DISPLAY, 0);
            return UI_REDRAW | UI_SAVE_SETTINGS;
        case UI_BRIGHTNESS:
            ui->brightness_index = ui->selected;
            screen(ui, vfo, UI_DISPLAY, 1);
            return UI_REDRAW | UI_SAVE_SETTINGS | UI_LIGHT;
        case UI_NETWORK:
            if (ui->selected == 0) {
                screen(ui, vfo, UI_BUSY, 0);
                snprintf(ui->message, sizeof ui->message, "Scanning networks...");
                return UI_REDRAW | UI_SCAN;
            }
            screen(ui, vfo, UI_SETTINGS, 1);
            break;
        case UI_WIFI_LIST:
            if (ui->selected == ui->network_count) screen(ui, vfo, UI_NETWORK, 0);
            else if (ui->networks[ui->selected].secured < 0)
                ui_message(ui, "Only open / WPA-WPA2 PSK supported");
            else {
                ui->network_selected = ui->selected;
                ui_clear_password(ui);
                screen(ui, vfo, UI_PASSWORD, 'a' - 32);
                ui->message[0] = 0;
            }
            break;
        case UI_PASSWORD:
            if (ui->selected < 95) {
                if (ui->password_length == 63)
                    snprintf(ui->message, sizeof ui->message, "Maximum 63 characters");
                else {
                    ui->password[ui->password_length++] = (char)(32 + ui->selected);
                    ui->password[ui->password_length] = 0;
                    ui->message[0] = 0;
                }
            } else if (ui->selected == 95) {
                if (ui->password_length)
                    ui->password[--ui->password_length] = 0;
                ui->message[0] = 0;
            } else if (ui->selected == 96) {
                if (ui->networks[ui->network_selected].secured && ui->password_length < 8)
                    snprintf(ui->message, sizeof ui->message, "Need 8-63 characters");
                else {
                    screen(ui, vfo, UI_BUSY, 0);
                    snprintf(ui->message, sizeof ui->message, "Connecting...");
                    return UI_REDRAW | UI_CONNECT;
                }
            } else {
                ui_clear_password(ui);
                screen(ui, vfo, UI_WIFI_LIST, ui->network_selected);
            }
            break;
        case UI_REBOOT:
            if (ui->selected == 1)
                return UI_RESTART;
            screen(ui, vfo, UI_SETTINGS, 3);
            break;
        case UI_INFO: screen(ui, vfo, UI_SETTINGS, 2); break;
        case UI_MESSAGE: screen(ui, vfo, UI_NETWORK, 0); return UI_REDRAW | UI_REFRESH;
        default: break;
    }
    return UI_REDRAW;
}

unsigned ui_button(Ui *ui, Vfo *vfo, int value, int64_t now) {
    if (value == 1 && !ui->pressed) {
        ui->last_activity = now;
        ui->pressed = 1;
        ui->pressed_at = now;
        ui->long_handled = 0;
        ui->wake_press = ui->asleep;
        if (ui->asleep) {
            ui->asleep = 0;
            ui->ring_remainder = vfo->ring_remainder = 0;
            return UI_REDRAW | UI_LIGHT;
        }
    } else if (value == 0 && ui->pressed) {
        ui->pressed = 0;
        ui->last_activity = now;
        if (!ui->wake_press && !ui->long_handled && now - ui->pressed_at >= 40) {
            if (now - ui->pressed_at >= UI_LONG_PRESS_MS) {
                ui->long_handled = 1;
                ui_clear_password(ui);
                screen(ui, vfo, ui->screen == UI_VFO ? UI_SETTINGS : UI_VFO, 0);
                return UI_REDRAW | UI_CANCEL;
            }
            return click(ui, vfo);
        }
    }
    return 0;
}

unsigned ui_tick(Ui *ui, int64_t now) {
    if (ui->pressed && !ui->wake_press && !ui->long_handled &&
        now - ui->pressed_at >= UI_LONG_PRESS_MS) {
        ui->long_handled = 1;
        ui_clear_password(ui);
        ui->screen = ui->screen == UI_VFO ? UI_SETTINGS : UI_VFO;
        ui->selected = 0;
        ui->ring_remainder = 0;
        return UI_REDRAW | UI_CANCEL;
    }
    unsigned seconds = ui_sleep_seconds[ui->sleep_index];
    if (!ui->asleep && !ui->pressed && ui->screen != UI_BUSY && seconds &&
        now - ui->last_activity >= (int64_t)seconds * 1000) {
        ui->asleep = 1;
        ui_clear_password(ui);
        if (ui->screen == UI_PASSWORD) {
            ui->screen = UI_NETWORK;
            ui->selected = 0;
        }
        ui->ring_remainder = 0;
        return UI_REDRAW | UI_LIGHT;
    }
    unsigned actions = 0;
    double target = ui_ring_target(ui);
    if (ui->meter_display != target) {
        double elapsed = (double)(now - ui->meter_display_at);
        if (ui->asleep || ui->screen != UI_VFO || !ui->meter_valid || !ui->meter_dbm)
            ui->meter_display = target;
        else if (ui->meter_display < target)
            ui->meter_display += (target - ui->meter_display) * (1 - exp(-elapsed / UI_METER_RISE_MS));
        else
            ui->meter_display = fmax(target, ui->meter_display - elapsed * UI_METER_FALL_DB_S / 1000);
        if (fabs(ui->meter_display - target) < 0.25)
            ui->meter_display = target;
        actions |= UI_REDRAW;
    }
    ui->meter_display_at = now;
    if (ui->meter_peak_valid && ui->meter_peak > ui->meter && now - ui->meter_peak_at >= UI_PEAK_HOLD_MS) {
        ui->meter_peak = ui->meter;
        ui->meter_peak_at = now;
        actions |= UI_REDRAW;
    }
    return actions;
}

int ui_ring_tx(const Ui *ui) {
    return ui->radio.transmitting && ui->radio.tx_valid && !isnan(ui->radio.power);
}

// Ring position in S-meter dBm; while transmitting, Po 0-100 W spans the full arc.
double ui_ring_target(const Ui *ui) {
    return ui_ring_tx(ui) ? -127 + fmax(0, fmin(1, ui->radio.power / 100)) * 114 : ui->meter;
}

void ui_meter(Ui *ui, int valid, int dbm, double value, int64_t now) {
    if (!ui->meter_valid || !ui->meter_dbm) {
        ui->meter_display = value;
        ui->meter_display_at = now;
    }
    ui->meter_valid = valid;
    ui->meter_dbm = dbm;
    ui->meter = value;
    if (!valid || !dbm) {
        ui->meter_peak_valid = 0;
        return;
    }
    if (!ui->meter_peak_valid || value >= ui->meter_peak || now - ui->meter_peak_at >= UI_PEAK_HOLD_MS) {
        ui->meter_peak_valid = 1;
        ui->meter_peak = value;
        ui->meter_peak_at = now;
    }
}

void ui_signal_text(double dbm, char text[12]) {
    dbm = round(dbm * 10) / 10;
    double over = dbm + 73;
    if (over >= 10) {
        snprintf(text, 12, "S9+%d", over >= 990 ? 990 : (int)(over / 10) * 10);
        return;
    }
    int s = dbm + 127 < 6 ? 1 : dbm + 127 >= 54 ? 9 : (int)((dbm + 127) / 6);
    snprintf(text, 12, "S%c", '0' + s);
}

void ui_drop_input(Ui *ui, Vfo *vfo) {
    ui->pressed = 0;
    ui->wake_press = 0;
    ui->ring_remainder = vfo->ring_remainder = 0;
}
