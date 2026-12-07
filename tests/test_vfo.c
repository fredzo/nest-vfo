#include "vfo.h"
#include "ui.h"

#include <assert.h>
#include <limits.h>
#include <stdio.h>
#include <string.h>

static unsigned press(Ui *ui, Vfo *vfo, int64_t now, int64_t duration) {
    unsigned actions = ui_button(ui, vfo, 1, now);
    return actions | ui_button(ui, vfo, 0, now + duration);
}

static void test_ui(void) {
    Vfo vfo;
    Ui ui;
    vfo_init(&vfo);
    ui_init(&ui, 0);
    assert(ui_tick(&ui, 29999) == 0);
    assert(ui_tick(&ui, 30000) & UI_LIGHT);
    assert(ui.asleep);
    unsigned step = vfo.step_index;
    assert(press(&ui, &vfo, 31000, 1200) & UI_LIGHT);
    assert(!ui.asleep && ui.screen == UI_VFO && vfo.step_index == step);

    assert(ui_tick(&ui, 62200) & UI_LIGHT);
    int64_t frequency = vfo.frequency;
    assert(ui_turn(&ui, &vfo, -240, 63000) & UI_LIGHT);
    assert(ui_turn(&ui, &vfo, -240, 63200) & UI_LIGHT);
    assert(vfo.frequency == frequency);
    assert(ui_turn(&ui, &vfo, -120, 63451) & UI_SAVE_VFO);
    assert(vfo.frequency == frequency + 1000);
    assert(ui_tick(&ui, 93450) == 0);
    assert(ui_tick(&ui, 93451) & UI_LIGHT);
    press(&ui, &vfo, 94000, 50);
    ui_button(&ui, &vfo, 1, 95000);
    assert(ui_tick(&ui, 95999) == 0);
    assert(ui_tick(&ui, 96000) & UI_CANCEL);
    assert(ui.screen == UI_SETTINGS);
    assert(ui_button(&ui, &vfo, 0, 96100) == 0);
    assert(vfo.step_index == step);
    assert(ui_turn(&ui, &vfo, -120, 96200) & UI_REDRAW);
    assert(ui.selected == 1 && vfo.frequency == frequency + 1000);
    ui_turn(&ui, &vfo, 120, 96300);
    press(&ui, &vfo, 96400, 50);
    assert(ui.screen == UI_DISPLAY);
    press(&ui, &vfo, 96500, 50);
    assert(ui.screen == UI_SLEEP && ui.selected == ui.sleep_index);
    ui_turn(&ui, &vfo, 240, 96600);
    assert(press(&ui, &vfo, 96700, 50) & UI_SAVE_SETTINGS);
    assert(ui_sleep_seconds[ui.sleep_index] == 0);
    assert(ui_tick(&ui, 9999999) == 0 && !ui.asleep);
    assert(ui_restore(&ui, 60, 1400) == 0);
    assert(ui_restore(&ui, 59, 1400) == -1);
    assert(ui_restore(&ui, 60, 0) == -1);
    assert(ui_sleep_seconds[ui.sleep_index] == 60 && ui_brightness[ui.brightness_index] == 1400);

    ui.screen = UI_BRIGHTNESS;
    ui.selected = 4;
    assert((press(&ui, &vfo, 10000000, 50) & (UI_SAVE_SETTINGS | UI_LIGHT)) ==
           (UI_SAVE_SETTINGS | UI_LIGHT));
    assert(ui_brightness[ui.brightness_index] == 2047);
    assert(press(&ui, &vfo, 10001000, 1000) & UI_CANCEL);
    assert(ui.screen == UI_VFO);
    assert(press(&ui, &vfo, 10003000, 39) == 0);
    assert(press(&ui, &vfo, 10004000, 40) & UI_SAVE_VFO);

    ui.screen = UI_PASSWORD;
    ui.networks[0].secured = 1;
    ui.selected = 96;
    assert(!(press(&ui, &vfo, 10005000, 50) & UI_CONNECT));
    assert(ui.screen == UI_PASSWORD && ui.message[0]);
    ui.selected = 'x' - 32;
    for (unsigned i = 0; i < 8; i++)
        press(&ui, &vfo, 10006000 + i * 100, 50);
    assert(strcmp(ui.password, "xxxxxxxx") == 0);
    ui.selected = 96;
    assert(press(&ui, &vfo, 10007000, 50) & UI_CONNECT);
    assert(ui.screen == UI_BUSY);
    assert(press(&ui, &vfo, 10008000, 1000) & UI_CANCEL);
    for (unsigned i = 0; i < sizeof ui.password; i++)
        assert(ui.password[i] == 0);
    ui.screen = UI_PASSWORD;
    ui.selected = 'a' - 32;
    press(&ui, &vfo, 10010000, 50);
    assert(ui_tick(&ui, 10070050) & UI_LIGHT);
    assert(ui.screen == UI_NETWORK && !ui.password_length);
    ui_drop_input(&ui, &vfo);
    assert(ui.ring_remainder == 0 && vfo.ring_remainder == 0 && !ui.pressed);
}

int main(void) {
    test_ui();
    Vfo vfo;
    vfo_init(&vfo);
    assert(vfo_turn(&vfo, -60, 120) == 0);
    assert(vfo_turn(&vfo, -60, 120) == 1);
    assert(vfo.frequency == 7163000);
    assert(vfo_turn(&vfo, 240, 120) == 1);
    assert(vfo.frequency == 7161000);
    assert(vfo_turn(&vfo, -50, 120) == 0);
    assert(vfo_turn(&vfo, 50, 120) == 0);
    assert(vfo.ring_remainder == 0);

    vfo_turn(&vfo, -119, 120);
    vfo_click(&vfo);
    assert(vfo.ring_remainder == 0);
    assert(vfo_turn(&vfo, -120, 120) == 1);
    assert(vfo.frequency == 7170000);
    for (unsigned i = 0; i < VFO_STEP_COUNT; i++)
        vfo_click(&vfo);
    assert(vfo.step_index == 4);

    assert(vfo_restore(&vfo, VFO_MAX_HZ, 5) == 0);
    assert(vfo_turn(&vfo, INT_MIN, 120) == 0);
    assert(vfo.frequency == VFO_MAX_HZ);
    assert(vfo_turn(&vfo, 120, 120) == 1);
    assert(vfo.frequency == VFO_MAX_HZ - 100000);
    assert(vfo_restore(&vfo, VFO_MIN_HZ, 5) == 0);
    vfo_turn(&vfo, INT_MAX, 120);
    assert(vfo.frequency == VFO_MIN_HZ);
    assert(vfo_restore(&vfo, 7162000, 3) == 0);
    assert(vfo_restore(&vfo, -1, 3) == -1);
    assert(vfo_restore(&vfo, 7162000, VFO_STEP_COUNT) == -1);
    assert(vfo.frequency == 7162000);
    assert(vfo_turn(&vfo, 120, 0) == -1);

    char text[16];
    vfo_frequency_text(&vfo, text);
    assert(strcmp(text, "7.162.000") == 0);
    assert(strcmp(vfo_band(&vfo), "40m") == 0);
    assert(vfo_restore(&vfo, 14074001, 0) == 0);
    vfo_frequency_text(&vfo, text);
    assert(strcmp(text, "14.074.001") == 0);
    assert(strcmp(vfo_band(&vfo), "20m") == 0);
    assert(vfo_restore(&vfo, 12345000, 0) == 0);
    assert(strcmp(vfo_band(&vfo), "--") == 0);

    assert(vfo_restore(&vfo, 7162130, 2) == 0 && strcmp(vfo_step_text(&vfo), "250 Hz") == 0);
    assert(vfo_turn(&vfo, -120, 120) == 1 && vfo.frequency == 7162250);
    assert(vfo_turn(&vfo, -120, 120) == 1 && vfo.frequency == 7162500);
    assert(vfo_restore(&vfo, 7162130, 2) == 0);
    assert(vfo_turn(&vfo, 120, 120) == 1 && vfo.frequency == 7162000);
    assert(vfo_restore(&vfo, 7162130, 3) == 0);
    assert(vfo_turn(&vfo, 240, 120) == 1 && vfo.frequency == 7161000);
    assert(vfo_restore(&vfo, 7162135, 0) == 0);
    assert(vfo_turn(&vfo, -120, 120) == 1 && vfo.frequency == 7162140);
    puts("VFO step grid rounding (10 Hz .. 100 kHz, 250 Hz) passed");
    puts("VFO tuning and UI sleep/wake, long press, settings and password lifecycle: passed");
    return 0;
}
