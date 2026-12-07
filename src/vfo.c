#include "vfo.h"

#include <stdio.h>

const int vfo_steps[VFO_STEP_COUNT] = {10, 100, 250, 1000, 10000, 100000};

void vfo_init(Vfo *vfo) {
    *vfo = (Vfo){.frequency = 7162000, .step_index = 3};
}

int vfo_restore(Vfo *vfo, int64_t frequency, unsigned step_index) {
    if (frequency < VFO_MIN_HZ || frequency > VFO_MAX_HZ || step_index >= VFO_STEP_COUNT)
        return -1;
    *vfo = (Vfo){.frequency = frequency, .step_index = step_index};
    return 0;
}

int vfo_turn(Vfo *vfo, int32_t counts, int counts_per_step) {
    if (counts_per_step <= 0)
        return -1;
    // The Nest ring reports negative counts clockwise.
    vfo->ring_remainder -= (int64_t)counts;
    int64_t detents = vfo->ring_remainder / counts_per_step;
    vfo->ring_remainder %= counts_per_step;
    if (!detents)
        return 0;
    // Snap to the step grid: the first detent lands on the next multiple in the turn direction.
    int64_t step = vfo_steps[vfo->step_index];
    int64_t base = vfo->frequency / step * step;
    if (detents < 0 && base != vfo->frequency)
        base += step;
    int64_t next = base + detents * step;
    if (next < VFO_MIN_HZ) {
        next = VFO_MIN_HZ;
        vfo->ring_remainder = 0;
    }
    if (next > VFO_MAX_HZ) {
        next = VFO_MAX_HZ;
        vfo->ring_remainder = 0;
    }
    int changed = next != vfo->frequency;
    vfo->frequency = next;
    return changed;
}

void vfo_click(Vfo *vfo) {
    vfo->step_index = (vfo->step_index + 1) % VFO_STEP_COUNT;
    vfo->ring_remainder = 0;
}

void vfo_frequency_text(const Vfo *vfo, char text[16]) {
    uint32_t hz = (uint32_t)vfo->frequency;
    snprintf(text, 16, "%u.%03u.%03u", hz / 1000000, hz / 1000 % 1000, hz % 1000);
}

const char *vfo_step_text(const Vfo *vfo) {
    static const char *labels[VFO_STEP_COUNT] = {"10 Hz", "100 Hz", "250 Hz", "1 kHz", "10 kHz", "100 kHz"};
    return labels[vfo->step_index];
}

const char *vfo_band(const Vfo *vfo) {
    static const struct { int64_t low, high; const char *label; } bands[] = {
        {1800000, 2000000, "160m"}, {3500000, 4000000, "80m"}, {5351500, 5366500, "60m"},
        {7000000, 7300000, "40m"}, {10100000, 10150000, "30m"}, {14000000, 14350000, "20m"},
        {18068000, 18168000, "17m"}, {21000000, 21450000, "15m"}, {24890000, 24990000, "12m"},
        {28000000, 29700000, "10m"}, {50000000, 54000000, "6m"}
    };
    for (unsigned i = 0; i < sizeof bands / sizeof bands[0]; i++)
        if (vfo->frequency >= bands[i].low && vfo->frequency <= bands[i].high)
            return bands[i].label;
    return "--";
}
