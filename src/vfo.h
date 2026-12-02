#ifndef NEST_VFO_H
#define NEST_VFO_H

#include <stdint.h>

#define VFO_FACE 480
#define VFO_MIN_HZ 100000
#define VFO_MAX_HZ 60000000
#define VFO_STEP_COUNT 6

typedef struct {
    int64_t frequency;
    unsigned step_index;
    int64_t ring_remainder;
} Vfo;

extern const int vfo_steps[VFO_STEP_COUNT];

void vfo_init(Vfo *vfo);
int vfo_turn(Vfo *vfo, int32_t counts, int counts_per_step);
void vfo_click(Vfo *vfo);
int vfo_restore(Vfo *vfo, int64_t frequency, unsigned step_index);
void vfo_frequency_text(const Vfo *vfo, char text[16]);
const char *vfo_band(const Vfo *vfo);
const char *vfo_step_text(const Vfo *vfo);
void vfo_render(const Vfo *vfo, uint32_t *pixels);

#endif
