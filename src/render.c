#include "vfo.h"
#include "ui.h"
#include "font.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define SCALE 2
#define SIZE (VFO_FACE * SCALE)
#define CYAN 0x39d9ef
#define WHITE 0xebf4fa
#define MUTED 0x778d9b

static uint32_t background[SIZE * SIZE];
static uint32_t menu_background[SIZE * SIZE];
static uint32_t canvas[SIZE * SIZE];

static uint32_t mix(uint32_t dst, uint32_t src, unsigned alpha) {
    unsigned r = (((dst >> 16) & 255) * (255 - alpha) + ((src >> 16) & 255) * alpha) / 255;
    unsigned g = (((dst >> 8) & 255) * (255 - alpha) + ((src >> 8) & 255) * alpha) / 255;
    unsigned b = ((dst & 255) * (255 - alpha) + (src & 255) * alpha) / 255;
    return r << 16 | g << 8 | b;
}

static void pixel(int x, int y, uint32_t color, unsigned alpha) {
    if (x >= 0 && y >= 0 && x < SIZE && y < SIZE)
        canvas[y * SIZE + x] = mix(canvas[y * SIZE + x], color, alpha);
}

static void disc(double x, double y, double radius, uint32_t color) {
    x *= SCALE;
    y *= SCALE;
    radius *= SCALE;
    for (int yy = (int)(y - radius - 1); yy <= (int)(y + radius + 1); yy++) {
        for (int xx = (int)(x - radius - 1); xx <= (int)(x + radius + 1); xx++) {
            double coverage = radius + 0.5 - hypot(xx + 0.5 - x, yy + 0.5 - y);
            if (coverage > 0)
                pixel(xx, yy, color, coverage >= 1 ? 255 : (unsigned)(coverage * 255));
        }
    }
}

static void line(double x1, double y1, double x2, double y2, double width, uint32_t color) {
    double distance = hypot(x2 - x1, y2 - y1);
    int steps = (int)(distance * SCALE * 2) + 1;
    for (int i = 0; i <= steps; i++) {
        double t = (double)i / steps;
        disc(x1 + (x2 - x1) * t, y1 + (y2 - y1) * t, width / 2, color);
    }
}

static void radial(double angle, double inner, double outer, double width, uint32_t color) {
    double radians = angle * 3.14159265358979323846 / 180;
    line(240 + sin(radians) * inner, 240 - cos(radians) * inner,
         240 + sin(radians) * outer, 240 - cos(radians) * outer, width, color);
}

static void arc(double from, double to, double radius, double width, uint32_t color) {
    for (double angle = from; angle <= to; angle += 0.2) {
        double radians = angle * 3.14159265358979323846 / 180;
        disc(240 + sin(radians) * radius, 240 - cos(radians) * radius, width / 2, color);
    }
}

static void text(const char *value, int center, int top, unsigned font_index, uint32_t color) {
    const VfoFont *font = &vfo_fonts[font_index];
    int width = (int)strlen(value) * font->advance;
    int left = center * SCALE - width / 2;
    int y0 = top * SCALE;
    for (const char *c = value; *c; c++, left += font->advance) {
        unsigned character = (unsigned char)*c;
        if (character < 32 || character > 126)
            character = '?';
        const unsigned char *glyph = font->pixels + (character - 32) * font->width * font->height;
        for (int y = 0; y < font->height; y++)
            for (int x = 0; x < font->width; x++)
                if (glyph[y * font->width + x])
                    pixel(left + x, y0 + y, color, glyph[y * font->width + x]);
    }
}

static void prepare_background(void) {
    for (int y = 0; y < SIZE; y++) {
        for (int x = 0; x < SIZE; x++) {
            double distance = hypot(x - SIZE / 2.0, y - SIZE / 2.0) / (SIZE / 2.0);
            double glow = fmax(0, 1 - distance);
            unsigned r = (unsigned)(5 + glow * 6), g = (unsigned)(10 + glow * 11), b = (unsigned)(16 + glow * 16);
            canvas[y * SIZE + x] = distance > 1 ? 0 : r << 16 | g << 8 | b;
        }
    }
    arc(-135, 135, 219, 2, 0x1c3443);
    arc(-135, 135, 207, 7, 0x19313d);
    arc(-135, -12, 207, 7, CYAN);
    for (int angle = -135; angle <= 135; angle += 15) {
        int major = (angle + 135) % 45 == 0;
        radial(angle, major ? 188 : 193, 200, major ? 2 : 1, major ? WHITE : MUTED);
    }
    text("NEST / VFO", 240, 78, 0, MUTED);
    text("VFO A", 175, 122, 1, WHITE);
    text("LOCAL", 323, 124, 0, CYAN);
    text("FREQUENCY", 240, 179, 0, MUTED);
    text("MHz . kHz . Hz", 240, 269, 0, MUTED);
    line(105, 297, 375, 297, 1, 0x25404d);
    text("STEP", 155, 319, 0, MUTED);
    text("PRESS TO CHANGE STEP", 240, 373, 0, WHITE);
    text("HOLD FOR SETTINGS", 240, 399, 0, MUTED);
    text("RADIO NOT CONNECTED", 240, 422, 0, MUTED);
    memcpy(background, canvas, sizeof background);
}

static void downsample(uint32_t *pixels) {
    for (int y = 0; y < VFO_FACE; y++) {
        for (int x = 0; x < VFO_FACE; x++) {
            unsigned r = 0, g = 0, b = 0;
            for (int yy = 0; yy < SCALE; yy++) {
                for (int xx = 0; xx < SCALE; xx++) {
                    uint32_t p = canvas[(y * SCALE + yy) * SIZE + x * SCALE + xx];
                    r += p >> 16 & 255;
                    g += p >> 8 & 255;
                    b += p & 255;
                }
            }
            pixels[y * VFO_FACE + x] = (r / 4) << 16 | (g / 4) << 8 | b / 4;
        }
    }
}

void vfo_render(const Vfo *vfo, uint32_t *pixels) {
    static int ready;
    if (!ready) {
        prepare_background();
        ready = 1;
    }
    memcpy(canvas, background, sizeof canvas);
    char frequency[16];
    vfo_frequency_text(vfo, frequency);
    text(frequency, 240, 204, vfo->frequency >= 10000000 ? 4 : 3, WHITE);
    text(vfo_band(vfo), 240, 151, 1, CYAN);
    text(vfo_step_text(vfo), 280, 311, 2, CYAN);
    double phase = (vfo->frequency % 100000) / 100000.0;
    radial(-135 + phase * 270, 204, 215, 3, WHITE);
    downsample(pixels);
}

void ui_render(const Ui *ui, const Vfo *vfo, uint32_t *pixels) {
    if (ui->asleep) {
        memset(pixels, 0, VFO_FACE * VFO_FACE * sizeof *pixels);
        return;
    }
    if (ui->screen == UI_VFO) {
        vfo_render(vfo, pixels);
        return;
    }
    static int menu_ready;
    if (!menu_ready) {
        memset(canvas, 0, sizeof canvas);
        disc(240, 240, 239, 0x0b1520);
        arc(-135, 135, 219, 2, 0x25404d);
        text("NEST / VFO", 240, 70, 0, MUTED);
        memcpy(menu_background, canvas, sizeof canvas);
        menu_ready = 1;
    }
    memcpy(canvas, menu_background, sizeof canvas);
    text(ui_title(ui), 240, 110, 1, WHITE);
    line(115, 149, 365, 149, 1, CYAN);
    if (ui->screen == UI_NETWORK) {
        char ssid[28];
        snprintf(ssid, sizeof ssid, "%.27s", ui->ssid);
        text(ssid, 240, 170, 0, CYAN);
        text(ui->address, 240, 196, 0, MUTED);
    } else if (ui->screen == UI_INFO) {
        text(ui->hostname, 240, 174, 0, CYAN);
        text(ui->kernel, 240, 201, 0, MUTED);
        text("Nest gen 3 / ARMv7", 240, 228, 0, MUTED);
        text("Radio not connected", 240, 255, 0, MUTED);
    } else if (ui->screen == UI_PASSWORD) {
        char length[40];
        snprintf(length, sizeof length, "%u characters (hidden)", ui->password_length);
        text(length, 240, 169, 0, MUTED);
        text(ui->message[0] ? ui->message : "ASCII / * = secured", 240, 197, 0, MUTED);
    } else if (ui->screen == UI_REBOOT) {
        text("Screen will turn off.", 240, 175, 0, MUTED);
        text("VFO restarts after boot.", 240, 202, 0, MUTED);
    } else if (ui->screen == UI_BUSY || ui->screen == UI_MESSAGE) {
        char first[28], second[28], third[28];
        snprintf(first, sizeof first, "%.26s", ui->message);
        size_t length = strlen(ui->message);
        snprintf(second, sizeof second, "%.26s", length > 26 ? ui->message + 26 : "");
        snprintf(third, sizeof third, "%.26s", length > 52 ? ui->message + 52 : "");
        text(first, 240, 185, 0, CYAN);
        text(second, 240, 212, 0, CYAN);
        text(third, 240, 239, 0, CYAN);
    }
    unsigned count = ui_item_count(ui);
    if (count) {
        int top = ui->screen == UI_INFO || ui->screen == UI_MESSAGE ? 315 : 270;
        char item[40];
        if (count > 2 && ui->screen != UI_PASSWORD) {
            ui_item_text(ui, (ui->selected + count - 1) % count, item);
            text(item, 240, top - 37, 0, MUTED);
        }
        ui_item_text(ui, ui->selected, item);
        text(item, 240, top, 1, CYAN);
        if (count > 1 && ui->screen != UI_PASSWORD) {
            ui_item_text(ui, (ui->selected + 1) % count, item);
            text(item, 240, top + 38, 0, MUTED);
        }
        text("TURN / PRESS TO SELECT", 240, 370, 0, WHITE);
    }
    text("HOLD TO RETURN TO VFO", 240, 400, 0, MUTED);
    downsample(pixels);
}
