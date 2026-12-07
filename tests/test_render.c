#include "ui.h"
#include "vfo.h"

#include <assert.h>
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

static uint32_t pixels[VFO_FACE * VFO_FACE], full[VFO_FACE * VFO_FACE];
static UiRect rects[UI_RECTS];

static uint32_t ring_pixel(double db) {
    double angle = (-135 + db * 270 / 114) * 3.14159265358979323846 / 180;
    int x = (int)lround(240 + sin(angle) * 207);
    int y = (int)lround(240 - cos(angle) * 207);
    return pixels[y * VFO_FACE + x];
}

static unsigned red(uint32_t color) { return color >> 16 & 255; }
static unsigned blue(uint32_t color) { return color & 255; }

static void signal(double dbm, const char *expected) {
    char text[12];
    ui_signal_text(dbm, text);
    assert(strcmp(text, expected) == 0);
}

static void assert_matches_full(Ui *ui, Vfo *vfo) {
    memcpy(full, pixels, sizeof full);
    ui->screen = UI_SETTINGS;
    ui_render(ui, vfo, pixels, rects);
    ui->screen = UI_VFO;
    assert(ui_render(ui, vfo, pixels, rects) == 1 && rects[0].width == VFO_FACE);
    assert(memcmp(full, pixels, sizeof full) == 0);
}

int main(void) {
    Ui ui;
    Vfo vfo;
    ui_init(&ui, 0);
    vfo_init(&vfo);
    ui_render(&ui, &vfo, pixels, rects);
    uint32_t inactive = ring_pixel(20);
    uint32_t inactive_far = ring_pixel(40);

    ui_meter(&ui, 1, 1, -107, 0);
    ui_render(&ui, &vfo, pixels, rects);
    uint32_t low = ring_pixel(3);
    assert(low != inactive && blue(low) > red(low));
    assert(ring_pixel(40) == inactive_far);
    uint32_t unlit_high = ring_pixel(110);

    ui_meter(&ui, 1, 1, -13, 0);
    assert(ui_tick(&ui, 20) == UI_REDRAW && ui.meter_display > -107 && ui.meter_display < -13);
    ui_tick(&ui, 300);
    assert(ui.meter_display == -13);
    ui_tick(&ui, 1000);
    ui_render(&ui, &vfo, pixels, rects);
    uint32_t high = ring_pixel(110);
    assert(high != unlit_high && red(high) > blue(high));
    assert(ring_pixel(3) == low && ring_pixel(57) != ring_pixel(3) && ring_pixel(57) != high);
    assert(ring_pixel(2) == ring_pixel(10) && ring_pixel(10) != ring_pixel(14));
    assert(ring_pixel(37) == ring_pixel(41) && ring_pixel(41) != ring_pixel(43));
    for (double db = 1; db < 114; db += 2) {
        uint32_t color = ring_pixel(db);
        unsigned green = color >> 8 & 255;
        assert(green <= red(color) || green <= blue(color));
    }

    ui_meter(&ui, 1, 1, -103, 1000);
    ui_tick(&ui, 2000);
    assert(fabs(ui.meter_display - -43) < 0.01);
    ui_tick(&ui, 4000);
    assert(ui.meter_display == -103 && ui_tick(&ui, 4100) == 0);

    ui_meter(&ui, 1, 1, -60, 4200);
    ui_tick(&ui, 4220);
    ui.meter_peak = -30;
    vfo.frequency += 10;
    vfo.step_index = 1;
    snprintf(ui.tci_status, sizeof ui.tci_status, "ONLINE");
    unsigned areas = ui_render(&ui, &vfo, pixels, rects);
    assert(areas > 1 && areas < UI_RECTS);
    assert_matches_full(&ui, &vfo);
    assert(ui_render(&ui, &vfo, pixels, rects) == 0);
    ui.meter_peak = -50;
    assert(ui_render(&ui, &vfo, pixels, rects) == 3);
    assert_matches_full(&ui, &vfo);
    vfo.frequency += 10;
    assert(ui_render(&ui, &vfo, pixels, rects) == 1 && rects[0].x > 60 && rects[0].width < 360 &&
           rects[0].height < 80);
    puts("Partial redraw matches full redraw");

    snprintf(ui.radio.model, sizeof ui.radio.model, "Icom IC-7300");
    snprintf(ui.radio.mode, sizeof ui.radio.mode, "USB");
    ui.radio.vfo = 'B';
    ui.radio.filter = 1;
    ui.radio.filter_width = 3000;
    ui.radio.tuner = 1;
    ui.radio.drive = 50;
    assert(ui_render(&ui, &vfo, pixels, rects) > 0);
    assert_matches_full(&ui, &vfo);
    ui.radio.transmitting = ui.radio.tx_valid = 1;
    ui.radio.power = 90;
    ui.radio.swr = 1.2;
    ui.radio.alc = 0.4;
    ui.radio.compression = 10;
    ui.radio.current = 15;
    assert(ui_tick(&ui, 4240) == UI_REDRAW && ui.meter_display < ui_ring_target(&ui));
    ui_tick(&ui, 6000);
    assert(fabs(ui.meter_display - (-127 + 0.9 * 114)) < 0.01);
    assert(ui_render(&ui, &vfo, pixels, rects) > 0);
    assert(ring_pixel(95) != unlit_high && ring_pixel(110) == unlit_high);
    assert_matches_full(&ui, &vfo);
    vfo.step_index = 2;
    assert(ui_render(&ui, &vfo, pixels, rects) > 0);
    assert_matches_full(&ui, &vfo);
    puts("Radio details, TX meters and Po ring partial redraw passed");
    ui.radio.transmitting = 0;
    ui_tick(&ui, 6020);
    assert(ui.meter_display > -50 && ui.meter_display < -24);
    ui_tick(&ui, 9000);
    assert(ui.meter_display == ui.meter);

    ui.meter_dbm = 0;
    ui_render(&ui, &vfo, pixels, rects);
    assert(ring_pixel(20) == inactive);
    puts("S-meter ring: waterfall colors and unavailable state passed");

    signal(-130, "S1");
    signal(-121, "S1");
    signal(-74, "S8");
    signal(-73, "S9");
    signal(-73.04, "S9");
    signal(-63.5, "S9");
    signal(-63, "S9+10");
    signal(-40, "S9+30");

    ui_init(&ui, 0);
    ui_meter(&ui, 1, 1, -50, 1000);
    ui_meter(&ui, 1, 1, -90, 2000);
    ui_tick(&ui, 2000);
    ui_tick(&ui, 4000);
    assert(ui.meter_peak == -50 && ui_tick(&ui, 5999) == 0);
    assert(ui_tick(&ui, 6000) == UI_REDRAW && ui.meter_peak == -90);
    ui_meter(&ui, 1, 1, -60, 6100);
    ui_meter(&ui, 1, 1, -80, 11099);
    assert(ui.meter_peak == -60);
    ui_meter(&ui, 1, 1, -85, 11100);
    assert(ui.meter_peak == -85);
    ui_meter(&ui, 0, 1, -85, 11200);
    assert(!ui.meter_peak_valid);
    puts("S-meter units and 5 s peak hold passed");
    return 0;
}
