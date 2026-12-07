#ifndef NEST_TCI_H
#define NEST_TCI_H

#include "ui.h"
#include "vfo.h"
#include <stddef.h>
#include <stdint.h>

typedef enum {
    TCI_DISABLED, TCI_ERROR, TCI_RETRY, TCI_CONNECTING, TCI_HANDSHAKE, TCI_WAITING, TCI_READY
} TciState;

typedef struct {
    int fd;
    TciState state;
    char host[16];
    unsigned port;
    int64_t deadline, next_meter, meter_at, sent_at, next_confirmation, next_ping, ping_at;
    int ping_pending;
    int meter_valid, meter_dbm;
    double meter;
    Radio radio;
    int64_t latest;
    int write_pending, confirmation_requested;
    char expected_accept[29];
    unsigned char input[8192], output[8192], message[4096];
    size_t input_len, output_len, output_pos, message_len;
    int fragmented;
    void *crypto;
} Tci;

enum { TCI_CHANGED = 1, TCI_FREQUENCY = 2 };

void tci_init(Tci *tci);
int tci_configure(Tci *tci, const char *host, unsigned port, int64_t now);
unsigned tci_tick(Tci *tci, Vfo *vfo, int64_t now);
unsigned tci_local_frequency(Tci *tci, int64_t previous, int64_t frequency, int step, int64_t now);
void tci_close(Tci *tci);
const char *tci_state_text(const Tci *tci);

#endif
