#define _POSIX_C_SOURCE 200809L
#include "tci.h"

#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

static int64_t now_ms(void) {
    struct timespec time;
    if (clock_gettime(CLOCK_MONOTONIC, &time) != 0) exit(1);
    return (int64_t)time.tv_sec * 1000 + time.tv_nsec / 1000000;
}

static void report(const Tci *tci, const Vfo *vfo) {
    printf("%s %lld %d %.1f\n", tci_state_text(tci), (long long)vfo->frequency,
           tci->meter_valid, tci->meter);
    fflush(stdout);
}

int main(int argc, char **argv) {
    if (argc != 2) return 2;
    Tci tci;
    Vfo vfo;
    tci_init(&tci);
    vfo_init(&vfo);
    if (tci_configure(&tci, "127.0.0.1", (unsigned)strtoul(argv[1], NULL, 10), now_ms()) != 0)
        return 2;
    int flags = fcntl(STDIN_FILENO, F_GETFL);
    if (flags < 0 || fcntl(STDIN_FILENO, F_SETFL, flags | O_NONBLOCK) < 0) return 2;
    report(&tci, &vfo);
    char pending[128];
    size_t used = 0;
    for (;;) {
        char buffer[128];
        ssize_t n = read(STDIN_FILENO, buffer, sizeof buffer);
        if (n == 0) break;
        if (n > 0) {
            for (ssize_t i = 0; i < n; i++) {
                if (buffer[i] == '\n') {
                    pending[used] = 0;
                    long long frequency;
                    if (sscanf(pending, "SET %lld", &frequency) == 1) {
                        int64_t previous = vfo.frequency;
                        vfo.frequency = frequency;
                        tci_local_frequency(&tci, previous, frequency, 1000, now_ms());
                        report(&tci, &vfo);
                    }
                    used = 0;
                } else if (used < sizeof pending - 1) pending[used++] = buffer[i];
            }
        }
        if (tci_tick(&tci, &vfo, now_ms())) report(&tci, &vfo);
        struct timespec delay = {.tv_nsec = 10000000};
        nanosleep(&delay, NULL);
    }
    tci_close(&tci);
    return 0;
}
