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
#define AMBER 0xf6be43
#define GREEN 0x4ade80
#define RED 0xf05a50
#define VIOLET 0xb070ff
#define METER_LEVELS 229

typedef struct { int x0, y0, x1, y1; } Box;

static uint32_t background[SIZE * SIZE];
static uint32_t menu_background[SIZE * SIZE];
static uint32_t canvas[SIZE * SIZE];
static struct { uint32_t offset; unsigned char level; } meter_pixels[SIZE * SIZE / 4];
static size_t meter_pixel_count;
static uint32_t meter_colors[METER_LEVELS];
static Box clip = {0, 0, SIZE, SIZE};

static uint32_t mix(uint32_t dst, uint32_t src, unsigned alpha) {
    unsigned r = (((dst >> 16) & 255) * (255 - alpha) + ((src >> 16) & 255) * alpha) / 255;
    unsigned g = (((dst >> 8) & 255) * (255 - alpha) + ((src >> 8) & 255) * alpha) / 255;
    unsigned b = ((dst & 255) * (255 - alpha) + (src & 255) * alpha) / 255;
    return r << 16 | g << 8 | b;
}

static int graduation(int db) {
    if (db > 54) return (db - 54) % 10 == 0;
    return db % 6 == 0 && db != 6 && db != 18 && db != 30;
}

static void prepare_meter_colors(void) {
    static const uint32_t segments[] = {
        0x0a1a6b, 0x12309e, 0x1a4fd0, 0x2a74ea, 0x4f9cf2, 0x8fbfe0,
        0xe6e07a, 0xf5d63a, 0xf8b230, 0xf68a2a, 0xf05a28, 0xe0242a};
    for (unsigned level = 0; level < METER_LEVELS; level++) {
        unsigned db = level / 2, segment = 0;
        for (unsigned edge = 1; edge < db + 1 && edge < 114; edge++)
            segment += graduation((int)edge);
        meter_colors[level] = segments[segment];
    }
}

static void pixel(int x, int y, uint32_t color, unsigned alpha) {
    if (x >= clip.x0 && y >= clip.y0 && x < clip.x1 && y < clip.y1)
        canvas[y * SIZE + x] = mix(canvas[y * SIZE + x], color, alpha);
}

static void disc(double x, double y, double radius, uint32_t color) {
    x *= SCALE;
    y *= SCALE;
    radius *= SCALE;
    int x0 = (int)(x - radius - 1), x1 = (int)(x + radius + 1);
    int y0 = (int)(y - radius - 1), y1 = (int)(y + radius + 1);
    if (x1 < clip.x0 || x0 >= clip.x1 || y1 < clip.y0 || y0 >= clip.y1) return;
    for (int yy = y0; yy <= y1; yy++) {
        for (int xx = x0; xx <= x1; xx++) {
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

static void text_left(const char *value, int left, int top, unsigned font_index, uint32_t color) {
    const VfoFont *font = &vfo_fonts[font_index];
    int y0 = top * SCALE;
    if (left + (int)strlen(value) * font->advance + 2 <= clip.x0 || left >= clip.x1 ||
        y0 + font->height <= clip.y0 || y0 >= clip.y1)
        return;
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

static int text_start(const char *value, int center, unsigned font_index) {
    return center * SCALE - (int)strlen(value) * vfo_fonts[font_index].advance / 2;
}

static void text(const char *value, int center, int top, unsigned font_index, uint32_t color) {
    text_left(value, text_start(value, center, font_index), top, font_index, color);
}

static void prepare_background(void) {
    prepare_meter_colors();
    for (int y = 0; y < SIZE; y++) {
        for (int x = 0; x < SIZE; x++) {
            double distance = hypot(x - SIZE / 2.0, y - SIZE / 2.0) / (SIZE / 2.0);
            double glow = fmax(0, 1 - distance);
            unsigned r = (unsigned)(5 + glow * 6), g = (unsigned)(10 + glow * 11), b = (unsigned)(16 + glow * 16);
            canvas[y * SIZE + x] = distance > 1 ? 0 : r << 16 | g << 8 | b;
        }
    }
    arc(-135, 135, 219, 2, 0x1c3443);
    arc(-135, 135, 207, 16, 0x354858);
    for (int db = 0; db <= 114; db++) {
        if (!graduation(db)) continue;
        double angle = -135 + db * 270.0 / 114;
        radial(angle, 194, 216, db == 54 ? 3 : 2, db > 54 ? AMBER : WHITE);
        if (db == 0) continue;
        char label[12];
        snprintf(label, sizeof label, db <= 54 ? "%d" : "+%d", db <= 54 ? db / 6 : db - 54);
        double radians = angle * 3.14159265358979323846 / 180;
        text(label, (int)lround(240 + sin(radians) * 180), (int)lround(232 - cos(radians) * 180), 0,
             db > 54 ? AMBER : WHITE);
    }
    for (int y = 0; y < SIZE; y++) {
        for (int x = 0; x < SIZE; x++) {
            int dx = 2 * x + 1 - SIZE, dy = 2 * y + 1 - SIZE;
            int radius_squared = dx * dx + dy * dy;
            if (radius_squared < 199 * 199 * 16 || radius_squared > 215 * 215 * 16) continue;
            double angle = atan2((double)dx, (double)-dy) * 180 / 3.14159265358979323846;
            if (angle < -135 || angle > 135) continue;
            double db = (angle + 135) * 114 / 270;
            double nearest = db <= 54 ? round(db / 6) * 6 : 54 + round((db - 54) / 10) * 10;
            if (!graduation((int)nearest) || fabs(db - nearest) >= 0.9 * 114 / 270) {
                if (meter_pixel_count == sizeof meter_pixels / sizeof meter_pixels[0]) {
                    fprintf(stderr, "nest-vfo: S-meter pixel capacity exceeded\n");
                    exit(1);
                }
                meter_pixels[meter_pixel_count].offset = (uint32_t)(y * SIZE + x);
                meter_pixels[meter_pixel_count++].level = 1 + (unsigned char)((angle + 135) * 228 / 270);
            }
        }
    }
    text("MHz . kHz . Hz", 240, 269, 0, MUTED);
    line(105, 297, 375, 297, 1, 0x25404d);
    text("STEP", 155, 319, 0, MUTED);
    text("HOLD FOR SETTINGS", 240, 393, 0, MUTED);
    memcpy(background, canvas, sizeof background);
}

static void status_text(const char *state, int top) {
    uint32_t color = strcmp(state, "ONLINE") == 0 ? GREEN :
                     strcmp(state, "OFFLINE") == 0 || strcmp(state, "ERROR") == 0 ? RED : MUTED;
    char status[40];
    snprintf(status, sizeof status, "TCI %s", state);
    int left = text_start(status, 240, 0);
    text_left("TCI ", left, top, 0, MUTED);
    text_left(state, left + 4 * vfo_fonts[0].advance, top, 0, color);
}

static void downsample(Box box, uint32_t *pixels) {
    for (int y = box.y0 / SCALE; y < box.y1 / SCALE; y++) {
        for (int x = box.x0 / SCALE; x < box.x1 / SCALE; x++) {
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

typedef struct {
    char label[6], value[12];
    unsigned width;
    uint32_t color;
} MeterRow;

typedef struct {
    int ready, meter_top, tx, tuner, filter_hz;
    unsigned level, font, step;
    double peak;
    uint32_t meter_color, squelch_color, split_color;
    char frequency[16], band[24], step_text[24], status[12], meter[40], signal[12], peak_text[24];
    char vfo[8], badge[4], mode[8], squelch[12], filter[16], width[16], split[12], power[20], model[24];
    MeterRow rows[5];
    char top[320];
} Frame;

static Frame shown;
static Box boxes[UI_RECTS];
static unsigned box_count;
static int box_overflow;

static void radio_frame(const Radio *radio, Frame *frame);

static void vfo_frame(const Ui *ui, const Vfo *vfo, Frame *frame) {
    memset(frame, 0, sizeof *frame);
    frame->ready = 1;
    frame->peak = -1;
    if (ui->meter_valid && ui->meter_dbm) {
        frame->level = (unsigned)(fmax(0, fmin(114, ui->meter_display + 127)) * 2);
        if (ui->meter_peak_valid) frame->peak = fmax(0, fmin(114, ui->meter_peak + 127));
        char signal[12];
        ui_signal_text(ui->meter, signal);
        snprintf(frame->signal, sizeof frame->signal, "%5s", signal);
        ui_signal_text(ui->meter_peak_valid ? ui->meter_peak : ui->meter, signal);
        snprintf(frame->peak_text, sizeof frame->peak_text, "PEAK %-5s", signal);
    }
    vfo_frequency_text(vfo, frame->frequency);
    frame->font = vfo->frequency >= 10000000 ? 4 : 3;
    frame->step = vfo->step_index;
    snprintf(frame->band, sizeof frame->band, "%s", vfo_band(vfo));
    snprintf(frame->step_text, sizeof frame->step_text, "%s", vfo_step_text(vfo));
    snprintf(frame->status, sizeof frame->status, "%s", ui->tci_status);
    if (ui->meter_valid) snprintf(frame->meter, sizeof frame->meter, "S-METER %6.1f%s",
                                  ui->meter, ui->meter_dbm ? " dBm" : "");
    else snprintf(frame->meter, sizeof frame->meter, "S-METER --");
    frame->meter_top = ui->meter_dbm ? 342 : 366;
    frame->meter_color = ui->meter_valid ? CYAN : MUTED;
    radio_frame(&ui->radio, frame);
    // While transmitting, the eased ring follows Po instead of the S-meter.
    if (ui_ring_tx(ui)) {
        frame->level = (unsigned)(fmax(0, fmin(114, ui->meter_display + 127)) * 2);
        frame->peak = -1;
    }
}

static void meter_row(MeterRow *row, const char *label, double value, double fraction, const char *format,
                      uint32_t color) {
    snprintf(row->label, sizeof row->label, "%s", label);
    if (isnan(value)) {
        snprintf(row->value, sizeof row->value, "-");
        return;
    }
    snprintf(row->value, sizeof row->value, format, value);
    row->width = (unsigned)lround(fmax(0, fmin(1, fraction)) * 100);
    row->color = color;
}

// TX meter scales and colours match the ESP32 TX METERS page.
static void radio_frame(const Radio *radio, Frame *frame) {
    if (radio->vfo) snprintf(frame->vfo, sizeof frame->vfo, "VFO %c", radio->vfo);
    else snprintf(frame->vfo, sizeof frame->vfo, "VFO");
    if (radio->model[0]) snprintf(frame->badge, sizeof frame->badge, "%s", radio->transmitting ? "TX" : "RX");
    frame->tx = radio->transmitting;
    snprintf(frame->mode, sizeof frame->mode, "%s", radio->mode);
    if (radio->squelch_open >= 0) snprintf(frame->squelch, sizeof frame->squelch, "SQL %s",
                                           radio->squelch_open ? "OPEN" : "CLOSED");
    frame->squelch_color = radio->squelch_open > 0 ? GREEN : MUTED;
    if (radio->filter >= 0) snprintf(frame->filter, sizeof frame->filter, "FIL%d", radio->filter);
    frame->filter_hz = radio->filter_width;
    if (radio->filter_width >= 1000)
        snprintf(frame->width, sizeof frame->width, "%.1f kHz", radio->filter_width / 1000.0);
    else if (radio->filter_width >= 0)
        snprintf(frame->width, sizeof frame->width, "%d Hz", radio->filter_width);
    if (radio->split >= 0) snprintf(frame->split, sizeof frame->split, "SPLIT %s", radio->split ? "ON" : "OFF");
    frame->split_color = radio->split > 0 ? AMBER : MUTED;
    frame->tuner = radio->tuner;
    if (radio->drive >= 0) snprintf(frame->power, sizeof frame->power, "PWR %d%%", radio->drive);
    snprintf(frame->model, sizeof frame->model, "%s", radio->model);
    if (frame->tx) {
        double valid = radio->tx_valid ? 0 : NAN;
        double swr = radio->swr + valid;
        meter_row(&frame->rows[0], "Po", radio->power + valid, radio->power / 100, "%.0f W", CYAN);
        meter_row(&frame->rows[1], "SWR", swr, (swr - 1) / 4, "%.1f",
                  swr <= 1.5 ? GREEN : swr <= 2.5 ? AMBER : RED);
        meter_row(&frame->rows[2], "ALC", radio->alc * 100 + valid, radio->alc, "%.0f%%",
                  radio->alc > 1 ? RED : AMBER);
        meter_row(&frame->rows[3], "COMP", radio->compression + valid, radio->compression / 30, "%.0f dB",
                  VIOLET);
        meter_row(&frame->rows[4], "Id", radio->current + valid, radio->current / 25, "%.1f A", CYAN);
    }
    char *p = frame->top;
    size_t left = sizeof frame->top;
    int n = snprintf(p, left, "%s|%s|%s|%s|%s|%s|%s|%s|%d|%06x|%06x|%d", frame->vfo, frame->badge, frame->band,
                     frame->mode, frame->squelch, frame->filter, frame->width, frame->split, frame->filter_hz,
                     frame->squelch_color, frame->split_color, frame->tx);
    for (unsigned i = 0; i < 5 && n > 0 && (size_t)n < left; i++) {
        p += n;
        left -= (size_t)n;
        const MeterRow *row = &frame->rows[i];
        n = snprintf(p, left, "|%s%s%u%06x", row->label, row->value, row->width, row->color);
    }
}

static void underline(const Frame *frame, double *x, double *half, double *y) {
    static const unsigned exponents[VFO_STEP_COUNT] = {1, 2, 2, 3, 4, 5};
    const VfoFont *digits = &vfo_fonts[frame->font];
    unsigned exponent = exponents[frame->step];
    unsigned digit = (unsigned)strlen(frame->frequency) - 1 - exponent - exponent / 3;
    // 250 Hz spans the hundreds and tens digits.
    double span = vfo_steps[frame->step] == 250 ? 2 : 1;
    *x = (text_start(frame->frequency, 240, frame->font) + (digit + span / 2) * digits->advance) / SCALE;
    *half = digits->advance * (0.36 + (span - 1) * 0.5) / SCALE;
    *y = 204 + (digits->height - 4) * 0.74 / SCALE + 6;
}

static void draw_ring(unsigned level) {
    size_t low = 0, high = meter_pixel_count;
    while (low < high) {
        size_t middle = (low + high) / 2;
        if (meter_pixels[middle].offset < (uint32_t)(clip.y0 * SIZE)) low = middle + 1;
        else high = middle;
    }
    for (size_t i = low; i < meter_pixel_count && meter_pixels[i].offset < (uint32_t)(clip.y1 * SIZE); i++) {
        unsigned position = meter_pixels[i].level;
        int x = (int)(meter_pixels[i].offset % SIZE);
        if (position - 1 < level && x >= clip.x0 && x < clip.x1)
            canvas[meter_pixels[i].offset] = meter_colors[position - 1];
    }
}

static void rect(double x0, double y0, double x1, double y1, uint32_t color) {
    for (int y = (int)(y0 * SCALE); y < (int)(y1 * SCALE); y++)
        for (int x = (int)(x0 * SCALE); x < (int)(x1 * SCALE); x++)
            pixel(x, y, color, 255);
}

static double badge(const char *label, double left, int top, uint32_t background_color, uint32_t color) {
    double width = strlen(label) * vfo_fonts[0].advance / (double)SCALE + 10;
    rect(left + 3, top, left + width - 3, top + 16, background_color);
    rect(left, top + 3, left + width, top + 13, background_color);
    disc(left + 3, top + 3, 3, background_color);
    disc(left + width - 3, top + 3, 3, background_color);
    disc(left + 3, top + 13, 3, background_color);
    disc(left + width - 3, top + 13, 3, background_color);
    text_left(label, (int)((left + 5) * SCALE), top + 3, 0, color);
    return width;
}

// Passband outline like the IC-7300 filter graphic: the top edge widens with the filter width.
static void filter_icon(int width_hz) {
    line(250, 170, 330, 170, 1.5, MUTED);
    if (width_hz <= 0) return;
    double half = 6 + 26 * fmin(1, width_hz / 3600.0);
    for (int y = 136 * SCALE; y < 167 * SCALE; y++) {
        double reach = (half + 10 * (y / (double)SCALE - 132) / 38 - 4) * SCALE;
        for (int x = (int)lround(290 * SCALE - reach); x < (int)lround(290 * SCALE + reach); x++)
            pixel(x, y, 0xf3b979, 255);
    }
    line(290 - half - 10, 170, 290 - half, 132, 2, CYAN);
    line(290 - half, 132, 290 + half, 132, 2, CYAN);
    line(290 + half, 132, 290 + half + 10, 170, 2, CYAN);
    line(290, 126, 290, 176, 1.5, WHITE);
}

static void draw_radio(const Frame *frame) {
    int vfo_width = (int)strlen(frame->vfo) * vfo_fonts[1].advance / SCALE;
    double badge_width = frame->badge[0] ? strlen(frame->badge) * vfo_fonts[0].advance / (double)SCALE + 18 : 0;
    double left = 240 - (vfo_width + badge_width) / 2;
    text_left(frame->vfo, (int)(left * SCALE), 77, 1, WHITE);
    if (frame->badge[0])
        badge(frame->badge, left + vfo_width + 8, 75, frame->tx ? RED : GREEN, 0x08121a);
    if (frame->tx) {
        for (unsigned i = 0; i < 5; i++) {
            const MeterRow *row = &frame->rows[i];
            int top = 100 + (int)i * 19;
            text_left(row->label, 168 * SCALE - (int)strlen(row->label) * vfo_fonts[1].advance, top, 1, MUTED);
            rect(176, top + 6, 276, top + 15, 0x1c3443);
            if (row->width) rect(176, top + 6, 176 + row->width, top + 15, row->color);
            text_left(row->value, 284 * SCALE, top, 1, WHITE);
        }
    } else {
        text(frame->band, 175, 104, 0, CYAN);
        if (frame->mode[0]) {
            double width = strlen(frame->mode) * vfo_fonts[0].advance / (double)SCALE + 10;
            badge(frame->mode, 230 - width / 2, 101, 0xf5d63a, 0x08121a);
        }
        text(frame->squelch, 298, 104, 0, frame->squelch_color);
        text(frame->filter, 195, 128, 0, WHITE);
        text(frame->width, 195, 145, 0, CYAN);
        text(frame->split, 195, 162, 0, frame->split_color);
        if (frame->filter_hz >= 0) filter_icon(frame->filter_hz);
        text("FREQUENCY", 240, 179, 0, MUTED);
    }
    if (frame->tuner >= 0)
        badge("TUNER", 105, 265, frame->tuner == 2 ? VIOLET : frame->tuner ? RED : 0x1c3443,
              frame->tuner ? 0x08121a : MUTED);
    text_left(frame->power, 375 * SCALE - (int)strlen(frame->power) * vfo_fonts[0].advance, 269, 0, CYAN);
    text(frame->model, 240, 430, 2, CYAN);
}

static void draw_frame(const Frame *frame) {
    draw_ring(frame->level);
    if (frame->peak >= 0)
        radial(-135 + frame->peak * 270 / 114, 199, 215, 2.5, VIOLET);
    double x, half, y;
    text(frame->frequency, 240, 204, frame->font, WHITE);
    underline(frame, &x, &half, &y);
    line(x - half, y, x + half, y, 3, CYAN);
    draw_radio(frame);
    text(frame->step_text, 280, 311, 2, CYAN);
    status_text(frame->status, 412);
    text(frame->meter, 240, frame->meter_top, 0, frame->meter_color);
    if (frame->signal[0]) {
        text(frame->signal, 156, 360, 2, WHITE);
        text(frame->peak_text, 280, 360, 2, VIOLET);
    }
}

static Box join(Box a, Box b) {
    if (a.x0 >= a.x1) return b;
    if (b.x0 >= b.x1) return a;
    return (Box){a.x0 < b.x0 ? a.x0 : b.x0, a.y0 < b.y0 ? a.y0 : b.y0,
                 a.x1 > b.x1 ? a.x1 : b.x1, a.y1 > b.y1 ? a.y1 : b.y1};
}

static Box text_box(const char *value, int center, int top, unsigned font) {
    if (!*value) return (Box){0, 0, 0, 0};
    int left = text_start(value, center, font);
    return (Box){left, top * SCALE, left + (int)strlen(value) * vfo_fonts[font].advance + 2,
                 top * SCALE + vfo_fonts[font].height};
}

static Box arc_box(double from, double to, double inner, double outer) {
    Box box = {SIZE, SIZE, 0, 0};
    for (double angle = from;; angle = fmin(to, angle + 1)) {
        double radians = angle * 3.14159265358979323846 / 180;
        for (double radius = inner; radius <= outer; radius += outer - inner) {
            int x = (int)((240 + sin(radians) * radius) * SCALE), y = (int)((240 - cos(radians) * radius) * SCALE);
            box = join(box, (Box){x, y, x + 1, y + 1});
        }
        if (angle >= to) return box;
    }
}

static void dirty(Box box) {
    if (box.x0 >= box.x1 || box.y0 >= box.y1) return;
    box.x0 = box.x0 - 4 < 0 ? 0 : (box.x0 - 4) & ~1;
    box.y0 = box.y0 - 4 < 0 ? 0 : (box.y0 - 4) & ~1;
    box.x1 = box.x1 + 5 > SIZE ? SIZE : (box.x1 + 5) & ~1;
    box.y1 = box.y1 + 5 > SIZE ? SIZE : (box.y1 + 5) & ~1;
    if (box_count == UI_RECTS) box_overflow = 1;
    else boxes[box_count++] = box;
}

static Box frequency_box(const Frame *frame) {
    double x, half, y;
    underline(frame, &x, &half, &y);
    return join(text_box(frame->frequency, 240, 204, frame->font),
                (Box){(int)((x - half - 2) * SCALE), (int)((y - 2) * SCALE),
                      (int)((x + half + 2) * SCALE) + 1, (int)((y + 2) * SCALE) + 1});
}

static Box status_box(const char *state) {
    char status[40];
    snprintf(status, sizeof status, "TCI %s", state);
    return text_box(status, 240, 412, 0);
}

static void peak_dirty(double peak) {
    if (peak < 0) return;
    double angle = -135 + peak * 270 / 114;
    dirty(arc_box(angle - 1.5, angle + 1.5, 196, 218));
}

static void changed_text(const char *before, const char *after, int center, int top, unsigned font) {
    if (strcmp(before, after) != 0)
        dirty(join(text_box(before, center, top, font), text_box(after, center, top, font)));
}

static void frame_dirty(const Frame *before, const Frame *after) {
    if (before->level != after->level) {
        unsigned low = before->level < after->level ? before->level : after->level;
        unsigned high = before->level ^ after->level ^ low;
        dirty(arc_box(-135 + low * 270.0 / 228 - 1, -135 + high * 270.0 / 228 + 1, 197, 217));
    }
    if (before->peak != after->peak) {
        peak_dirty(before->peak);
        peak_dirty(after->peak);
    }
    if (strcmp(before->frequency, after->frequency) != 0 || before->font != after->font ||
        before->step != after->step)
        dirty(join(frequency_box(before), frequency_box(after)));
    if (strcmp(before->top, after->top) != 0)
        dirty((Box){100 * SCALE, 74 * SCALE, 380 * SCALE, 198 * SCALE});
    if (before->tuner != after->tuner || strcmp(before->power, after->power) != 0)
        dirty((Box){100 * SCALE, 262 * SCALE, 380 * SCALE, 287 * SCALE});
    changed_text(before->model, after->model, 240, 430, 2);
    changed_text(before->step_text, after->step_text, 280, 311, 2);
    if (strcmp(before->status, after->status) != 0)
        dirty(join(status_box(before->status), status_box(after->status)));
    if (strcmp(before->meter, after->meter) != 0 || before->meter_top != after->meter_top ||
        before->meter_color != after->meter_color)
        dirty(join(text_box(before->meter, 240, before->meter_top, 0),
                   text_box(after->meter, 240, after->meter_top, 0)));
    changed_text(before->signal, after->signal, 156, 360, 2);
    changed_text(before->peak_text, after->peak_text, 280, 360, 2);
}

static unsigned vfo_render(const Ui *ui, const Vfo *vfo, uint32_t *pixels, UiRect *rects) {
    static int ready;
    if (!ready) {
        prepare_background();
        ready = 1;
    }
    Frame frame;
    vfo_frame(ui, vfo, &frame);
    box_count = 0;
    box_overflow = !shown.ready;
    if (shown.ready) frame_dirty(&shown, &frame);
    if (box_overflow) {
        boxes[0] = (Box){0, 0, SIZE, SIZE};
        box_count = 1;
    }
    for (unsigned i = 0; i < box_count; i++) {
        clip = boxes[i];
        for (int y = clip.y0; y < clip.y1; y++)
            memcpy(canvas + y * SIZE + clip.x0, background + y * SIZE + clip.x0,
                   (size_t)(clip.x1 - clip.x0) * sizeof *canvas);
        draw_frame(&frame);
        downsample(clip, pixels);
        if (rects)
            rects[i] = (UiRect){clip.x0 / SCALE, clip.y0 / SCALE,
                                (clip.x1 - clip.x0) / SCALE, (clip.y1 - clip.y0) / SCALE};
    }
    clip = (Box){0, 0, SIZE, SIZE};
    shown = frame;
    return box_count;
}
unsigned ui_render(const Ui *ui, const Vfo *vfo, uint32_t *pixels, UiRect rects[UI_RECTS]) {
    if (ui->screen == UI_VFO && !ui->asleep)
        return vfo_render(ui, vfo, pixels, rects);
    shown.ready = 0;
    if (rects) rects[0] = (UiRect){0, 0, VFO_FACE, VFO_FACE};
    if (ui->asleep) {
        memset(pixels, 0, VFO_FACE * VFO_FACE * sizeof *pixels);
        return 1;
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
        status_text(ui->tci_status, 255);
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
    downsample((Box){0, 0, SIZE, SIZE}, pixels);
    return 1;
}
