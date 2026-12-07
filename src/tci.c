#define _POSIX_C_SOURCE 200809L
#include "tci.h"

#include <arpa/inet.h>
#include <ctype.h>
#include <dlfcn.h>
#include <errno.h>
#include <fcntl.h>
#include <math.h>
#include <netinet/tcp.h>
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/socket.h>
#include <unistd.h>

#define RETRY_MS 3000
#define CONNECT_MS 5000
#define REQUEST_MS 5000
#define METER_MS 1000
#define METER_STALE_MS 3500
#define CONFIRM_DELAY_MS 250
#define CONFIRM_RETRY_MS 500

typedef unsigned char *(*Sha1)(const unsigned char *, size_t, unsigned char *);

static void reset_buffers(Tci *tci) {
    tci->input_len = tci->output_len = tci->output_pos = tci->message_len = 0;
    tci->fragmented = 0;
    tci->write_pending = tci->confirmation_requested = 0;
    tci->ping_pending = 0;
    tci->meter_valid = 0;
    tci->meter_dbm = 0;
    radio_reset(&tci->radio);
}

void tci_init(Tci *tci) {
    *tci = (Tci){.fd = -1};
    radio_reset(&tci->radio);
}

static void disconnect(Tci *tci, int64_t now, const char *reason) {
    if (reason) fprintf(stderr, "nest-vfo: TCI: %s\n", reason);
    if (tci->fd >= 0) close(tci->fd);
    tci->fd = -1;
    reset_buffers(tci);
    tci->state = TCI_RETRY;
    tci->deadline = now + RETRY_MS;
}

void tci_close(Tci *tci) {
    if (tci->fd >= 0) close(tci->fd);
    if (tci->crypto) dlclose(tci->crypto);
    tci_init(tci);
}

int tci_configure(Tci *tci, const char *host, unsigned port, int64_t now) {
    struct in_addr address;
    if (!host || inet_pton(AF_INET, host, &address) != 1 || port == 0 || port > 65535)
        return -1;
    tci_close(tci);
    snprintf(tci->host, sizeof tci->host, "%s", host);
    tci->port = port;
    tci->crypto = dlopen("libcrypto.so.1.0.0", RTLD_NOW | RTLD_LOCAL);
    if (!tci->crypto) tci->crypto = dlopen("libcrypto.so.3", RTLD_NOW | RTLD_LOCAL);
    if (!tci->crypto || !dlsym(tci->crypto, "SHA1")) {
        fprintf(stderr, "nest-vfo: TCI: libcrypto SHA1 unavailable: %s\n", dlerror());
        tci_close(tci);
        return -1;
    }
    tci->state = TCI_RETRY;
    tci->deadline = now;
    return 0;
}

const char *tci_state_text(const Tci *tci) {
    static const char *states[] = {"DISABLED", "ERROR", "OFFLINE", "CONNECTING", "CONNECTING", "WAITING", "ONLINE"};
    return states[tci->state];
}

static int random_bytes(unsigned char *buffer, size_t length) {
    int fd = open("/dev/urandom", O_RDONLY | O_CLOEXEC);
    if (fd < 0) return -1;
    size_t offset = 0;
    while (offset < length) {
        ssize_t n = read(fd, buffer + offset, length - offset);
        if (n < 0 && errno == EINTR) continue;
        if (n <= 0) {
            close(fd);
            return -1;
        }
        offset += (size_t)n;
    }
    close(fd);
    return 0;
}

static void base64(const unsigned char *bytes, size_t length, char *out) {
    static const char alphabet[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    size_t i = 0, j = 0;
    while (i < length) {
        size_t remain = length - i;
        unsigned value = (unsigned)bytes[i++] << 16;
        if (remain > 1) value |= (unsigned)bytes[i++] << 8;
        if (remain > 2) value |= bytes[i++];
        out[j++] = alphabet[(value >> 18) & 63];
        out[j++] = alphabet[(value >> 12) & 63];
        out[j++] = remain > 1 ? alphabet[(value >> 6) & 63] : '=';
        out[j++] = remain > 2 ? alphabet[value & 63] : '=';
    }
    out[j] = 0;
}

static int handshake(Tci *tci, int64_t now) {
    unsigned char nonce[16], digest[20];
    char key[25], input[61];
    if (random_bytes(nonce, sizeof nonce) != 0) return -1;
    base64(nonce, sizeof nonce, key);
    snprintf(input, sizeof input, "%s258EAFA5-E914-47DA-95CA-C5AB0DC85B11", key);
    void *symbol = dlsym(tci->crypto, "SHA1");
    Sha1 sha;
    _Static_assert(sizeof sha == sizeof symbol, "POSIX function pointer size");
    memcpy(&sha, &symbol, sizeof sha);
    if (!sha || !sha((const unsigned char *)input, strlen(input), digest)) return -1;
    base64(digest, sizeof digest, tci->expected_accept);
    int n = snprintf((char *)tci->output, sizeof tci->output,
                     "GET / HTTP/1.1\r\nHost: %s:%u\r\nUpgrade: websocket\r\n"
                     "Connection: Upgrade\r\nSec-WebSocket-Key: %s\r\n"
                     "Sec-WebSocket-Version: 13\r\n\r\n", tci->host, tci->port, key);
    if (n < 0 || (size_t)n >= sizeof tci->output) return -1;
    tci->output_len = (size_t)n;
    tci->output_pos = 0;
    tci->state = TCI_HANDSHAKE;
    tci->deadline = now + CONNECT_MS;
    return 0;
}

static int queue_frame(Tci *tci, unsigned opcode, const void *payload, size_t length) {
    if (length > 125) return -1;
    if (tci->output_pos) {
        memmove(tci->output, tci->output + tci->output_pos, tci->output_len - tci->output_pos);
        tci->output_len -= tci->output_pos;
        tci->output_pos = 0;
    }
    if (tci->output_len + 6 + length > sizeof tci->output) return -1;
    unsigned char mask[4];
    if (random_bytes(mask, sizeof mask) != 0) return -1;
    unsigned char *p = tci->output + tci->output_len;
    p[0] = 0x80 | (unsigned char)opcode;
    p[1] = 0x80 | (unsigned char)length;
    memcpy(p + 2, mask, 4);
    const unsigned char *source = payload;
    for (size_t i = 0; i < length; i++) p[6 + i] = source[i] ^ mask[i % 4];
    tci->output_len += 6 + length;
    return 0;
}

static int send_text(Tci *tci, const char *text) {
    return queue_frame(tci, 1, text, strlen(text));
}

static int start_connect(Tci *tci, int64_t now) {
    int fd = socket(AF_INET, SOCK_STREAM, 0);
    if (fd < 0) return -1;
    int flags = fcntl(fd, F_GETFL);
    int no_delay = 1;
    if (flags < 0 || fcntl(fd, F_SETFL, flags | O_NONBLOCK) < 0 ||
        fcntl(fd, F_SETFD, FD_CLOEXEC) < 0 ||
        setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, &no_delay, sizeof no_delay) != 0) {
        close(fd);
        return -1;
    }
    struct sockaddr_in address = {.sin_family = AF_INET, .sin_port = htons((uint16_t)tci->port)};
    if (inet_pton(AF_INET, tci->host, &address.sin_addr) != 1) {
        close(fd);
        return -1;
    }
    int result = connect(fd, (struct sockaddr *)&address, sizeof address);
    if (result != 0 && errno != EINPROGRESS) {
        close(fd);
        return -1;
    }
    tci->fd = fd;
    tci->state = TCI_CONNECTING;
    tci->deadline = now + CONNECT_MS;
    return 0;
}

static int header_token(const char *value, const char *token) {
    size_t len = strlen(token);
    while (*value) {
        while (*value == ' ' || *value == '\t' || *value == ',') value++;
        const char *end = value;
        while (*end && *end != ',') end++;
        const char *last = end;
        while (last > value && (last[-1] == ' ' || last[-1] == '\t')) last--;
        if ((size_t)(last - value) == len && strncasecmp(value, token, len) == 0) return 1;
        value = end;
    }
    return 0;
}

static int parse_handshake(Tci *tci, int64_t now) {
    unsigned char *end = NULL;
    for (size_t i = 3; i < tci->input_len; i++)
        if (memcmp(tci->input + i - 3, "\r\n\r\n", 4) == 0) {
            end = tci->input + i + 1;
            break;
        }
    if (!end) return tci->input_len >= 4096 ? -1 : 0;
    size_t size = (size_t)(end - tci->input);
    if (size >= 4096) return -1;
    char headers[4096];
    memcpy(headers, tci->input, size);
    headers[size] = 0;
    char *save = NULL, *line = strtok_r(headers, "\r\n", &save);
    if (!line || (strncmp(line, "HTTP/1.1 101 ", 13) != 0 && strcmp(line, "HTTP/1.1 101") != 0))
        return -1;
    int upgrade = 0, connection = 0, accept = 0;
    while ((line = strtok_r(NULL, "\r\n", &save))) {
        char *colon = strchr(line, ':');
        if (!colon) return -1;
        *colon++ = 0;
        while (*colon == ' ' || *colon == '\t') colon++;
        char *tail = colon + strlen(colon);
        while (tail > colon && (tail[-1] == ' ' || tail[-1] == '\t')) *--tail = 0;
        if (strcasecmp(line, "Upgrade") == 0) upgrade |= header_token(colon, "websocket");
        else if (strcasecmp(line, "Connection") == 0) connection |= header_token(colon, "upgrade");
        else if (strcasecmp(line, "Sec-WebSocket-Accept") == 0) {
            if (accept || strcmp(colon, tci->expected_accept) != 0) return -1;
            accept = 1;
        } else if (strcasecmp(line, "Sec-WebSocket-Extensions") == 0 && *colon) return -1;
    }
    if (!upgrade || !connection || !accept) return -1;
    memmove(tci->input, end, tci->input_len - size);
    tci->input_len -= size;
    tci->state = TCI_WAITING;
    tci->deadline = now + REQUEST_MS;
    tci->next_meter = now;
    tci->next_ping = now + 15000;
    if (send_text(tci, "vfo:0,0;") != 0 ||
        send_text(tci, "rx_sensors_enable:true,30;") != 0 ||
        send_text(tci, "tx_sensors_enable:true,30;") != 0) return -1;
    return 1;
}

static int split_args(char *text, char *args[], int max) {
    int count = 0;
    while (count < max) {
        char *comma = strchr(text, ',');
        if (comma) *comma = 0;
        while (isspace((unsigned char)*text)) text++;
        char *end = text + strlen(text);
        while (end > text && isspace((unsigned char)end[-1])) *--end = 0;
        args[count++] = text;
        if (!comma) break;
        text = comma + 1;
    }
    return count;
}

static double number(const char *text) {
    char *end;
    double value = strtod(text, &end);
    return end != text && *end == 0 && isfinite(value) ? value : NAN;
}

static int whole(const char *text) {
    double value = number(text);
    return isnan(value) || value < 0 || value > 1000000 ? -1 : (int)lround(value);
}

static int flag(const char *text, const char *on, const char *off) {
    return strcasecmp(text, on) == 0 ? 1 : strcasecmp(text, off) == 0 ? 0 : -1;
}

// Radio details: standard DEVICE, MODULATION, TRX, DRIVE, SPLIT_ENABLE plus the ESP32 "rig_" extensions.
static unsigned handle_radio(Tci *tci, const char *name, char *text) {
    static const char *modes[][2] = {{"am", "AM"}, {"sam", "AM"}, {"dsb", "DSB"}, {"lsb", "LSB"},
                                     {"usb", "USB"}, {"cw", "CW"}, {"nfm", "FM"}, {"wfm", "WFM"},
                                     {"digl", "LSB-D"}, {"digu", "USB-D"}, {"drm", "DRM"}};
    char *args[6];
    int count = split_args(text, args, 6);
    Radio *radio = &tci->radio, before = *radio;
    if (strcasecmp(name, "device") == 0) {
        snprintf(radio->model, sizeof radio->model, "%s", args[0]);
        return memcmp(&before, radio, sizeof before) ? TCI_CHANGED : 0;
    }
    int known = strcasecmp(name, "modulation") == 0 || strcasecmp(name, "trx") == 0 ||
                strcasecmp(name, "drive") == 0 || strcasecmp(name, "split_enable") == 0 ||
                strncasecmp(name, "rig_", 4) == 0;
    if (!known || count < 2 || strcmp(args[0], "0") != 0) return 0;
    if (strcasecmp(name, "modulation") == 0) {
        snprintf(radio->mode, sizeof radio->mode, "%.7s", args[1]);
        for (unsigned i = 0; i < sizeof modes / sizeof modes[0]; i++)
            if (strcasecmp(args[1], modes[i][0]) == 0) snprintf(radio->mode, sizeof radio->mode, "%s", modes[i][1]);
    } else if (strcasecmp(name, "trx") == 0) {
        radio->transmitting = flag(args[1], "true", "false") == 1;
        if (!radio->transmitting) radio->tx_valid = 0;
    } else if (strcasecmp(name, "drive") == 0) {
        radio->drive = whole(args[1]);
    } else if (strcasecmp(name, "split_enable") == 0) {
        radio->split = flag(args[1], "true", "false");
    } else if (strcasecmp(name, "rig_vfo") == 0) {
        radio->vfo = strcasecmp(args[1], "A") == 0 ? 'A' : strcasecmp(args[1], "B") == 0 ? 'B' : 0;
    } else if (strcasecmp(name, "rig_filter") == 0 && count >= 3) {
        radio->filter = whole(args[1]);
        radio->filter_width = whole(args[2]);
    } else if (strcasecmp(name, "rig_tuner") == 0) {
        radio->tuner = strcasecmp(args[1], "tuning") == 0 ? 2 : flag(args[1], "on", "off");
    } else if (strcasecmp(name, "rig_squelch") == 0) {
        radio->squelch_open = flag(args[1], "open", "closed");
    } else if (strcasecmp(name, "rig_tx_meters") == 0 && count >= 6) {
        radio->power = number(args[1]);
        radio->swr = number(args[2]);
        radio->alc = number(args[3]);
        radio->compression = number(args[4]);
        radio->current = number(args[5]);
        radio->tx_valid = radio->transmitting;
    } else return 0;
    return memcmp(&before, radio, sizeof before) ? TCI_CHANGED : 0;
}

static unsigned handle_command(Tci *tci, Vfo *vfo, char *command, int64_t now) {
    while (isspace((unsigned char)*command)) command++;
    char *colon = strchr(command, ':');
    if (!colon) return 0;
    *colon++ = 0;
    int is_vfo = strcasecmp(command, "vfo") == 0;
    int is_meter = strcasecmp(command, "rx_smeter") == 0;
    int is_sensor = strcasecmp(command, "rx_sensors") == 0;
    if (!is_vfo && !is_meter && !is_sensor) return handle_radio(tci, command, colon);
    int trx, channel = 0, consumed = 0;
    double value;
    int fields = is_sensor
        ? sscanf(colon, " %d , %lf %n", &trx, &value, &consumed)
        : sscanf(colon, " %d , %d , %lf %n", &trx, &channel, &value, &consumed);
    if (fields != (is_sensor ? 2 : 3) ||
        colon[consumed] != 0 || !isfinite(value)) {
        fprintf(stderr, "nest-vfo: TCI: invalid %s message\n", command);
        return 0;
    }
    if (trx != 0 || channel != 0) return 0;
    if (is_meter || is_sensor) {
        if (is_meter && tci->meter_dbm) return 0;
        if (value < -200 || value > 200) {
            fprintf(stderr, "nest-vfo: TCI: out-of-range S-meter value\n");
            return 0;
        }
        tci->meter = value;
        tci->meter_valid = 1;
        tci->meter_dbm = is_sensor;
        tci->meter_at = now;
        return TCI_CHANGED;
    }
    if (value < VFO_MIN_HZ || value > VFO_MAX_HZ || floor(value) != value) {
        fprintf(stderr, "nest-vfo: TCI: invalid/out-of-range VFO frequency\n");
        return 0;
    }
    int64_t frequency = (int64_t)value;
    if (tci->write_pending) {
        if (!tci->confirmation_requested || tci->output_len || frequency != tci->latest) return 0;
        tci->write_pending = 0;
        tci->confirmation_requested = 0;
    }
    unsigned changed = TCI_CHANGED;
    if (vfo->frequency != frequency) {
        vfo->frequency = frequency;
        vfo->ring_remainder = 0;
        changed |= TCI_FREQUENCY;
    }
    tci->state = TCI_READY;
    return changed;
}

static unsigned parse_messages(Tci *tci, Vfo *vfo, int64_t now) {
    if (memchr(tci->message, 0, tci->message_len)) return 0;
    tci->message[tci->message_len] = 0;
    unsigned changes = 0;
    char *current = (char *)tci->message;
    char *end;
    while ((end = strchr(current, ';'))) {
        *end = 0;
        changes |= handle_command(tci, vfo, current, now);
        current = end + 1;
    }
    if (*current) fprintf(stderr, "nest-vfo: TCI: unterminated message ignored\n");
    return changes;
}

static int parse_frames(Tci *tci, Vfo *vfo, int64_t now, unsigned *changes) {
    while (tci->input_len >= 2) {
        unsigned char *p = tci->input;
        unsigned opcode = p[0] & 15, fin = p[0] & 128;
        if ((p[0] & 0x70) || (p[1] & 0x80)) return -1;
        uint64_t length = p[1] & 127;
        size_t header = 2;
        if (length == 126) {
            if (tci->input_len < 4) return 0;
            length = (unsigned)p[2] * 256 + p[3];
            header = 4;
            if (length < 126) return -1;
        } else if (length == 127) {
            if (tci->input_len < 10) return 0;
            length = 0;
            for (int i = 2; i < 10; i++) length = (length << 8) | p[i];
            header = 10;
            if (length < 65536) return -1;
        }
        if (length > sizeof tci->message - 1 || header + length > sizeof tci->input) return -1;
        if (tci->input_len < header + length) return 0;
        if (opcode >= 8) {
            if (!fin || length > 125) return -1;
            if (opcode == 8) return -1;
            if (opcode == 9 && queue_frame(tci, 10, p + header, (size_t)length) != 0) return -1;
            if (opcode == 10 && length == 0) tci->ping_pending = 0;
            if (opcode != 9 && opcode != 10) return -1;
        } else {
            if (opcode == 1) {
                if (tci->fragmented) return -1;
                tci->message_len = 0;
                tci->fragmented = !fin;
            } else if (opcode == 0) {
                if (!tci->fragmented) return -1;
            } else return -1;
            if (tci->message_len + length >= sizeof tci->message) return -1;
            memcpy(tci->message + tci->message_len, p + header, (size_t)length);
            tci->message_len += (size_t)length;
            if (fin) {
                *changes |= parse_messages(tci, vfo, now);
                tci->fragmented = 0;
                tci->message_len = 0;
            }
        }
        size_t used = header + (size_t)length;
        memmove(tci->input, tci->input + used, tci->input_len - used);
        tci->input_len -= used;
    }
    return 0;
}

unsigned tci_local_frequency(Tci *tci, int64_t previous, int64_t frequency, int step, int64_t now) {
    if (tci->state != TCI_READY || previous == frequency) return 0;
    if (previous < VFO_MIN_HZ || previous > VFO_MAX_HZ ||
        frequency < VFO_MIN_HZ || frequency > VFO_MAX_HZ || step <= 0) {
        disconnect(tci, now, "invalid local frequency update");
        return TCI_CHANGED;
    }
    int64_t current = previous;
    while (current != frequency) {
        if (current < frequency) current = frequency - current < step ? frequency : current + step;
        else current = current - frequency < step ? frequency : current - step;
        char text[64];
        snprintf(text, sizeof text, "vfo:0,0,%lld;", (long long)current);
        if (send_text(tci, text) != 0) {
            disconnect(tci, now, "cannot queue VFO frequency; reconnecting");
            return TCI_CHANGED;
        }
    }
    tci->latest = frequency;
    tci->write_pending = 1;
    tci->confirmation_requested = 0;
    tci->sent_at = now;
    tci->next_confirmation = now + CONFIRM_DELAY_MS;
    return 0;
}

unsigned tci_tick(Tci *tci, Vfo *vfo, int64_t now) {
    unsigned changes = 0;
    if (tci->state == TCI_DISABLED || tci->state == TCI_ERROR) return 0;
    if (tci->state == TCI_RETRY && now >= tci->deadline) {
        if (start_connect(tci, now) != 0) disconnect(tci, now, strerror(errno));
        changes |= TCI_CHANGED;
    }
    if (tci->state == TCI_CONNECTING) {
        struct pollfd descriptor = {.fd = tci->fd, .events = POLLOUT};
        int ready = poll(&descriptor, 1, 0);
        if (ready < 0 && errno != EINTR) disconnect(tci, now, strerror(errno));
        else if (ready > 0) {
            int error = 0;
            socklen_t len = sizeof error;
            if (getsockopt(tci->fd, SOL_SOCKET, SO_ERROR, &error, &len) != 0 || error) {
                disconnect(tci, now, error ? strerror(error) : strerror(errno));
            } else if (handshake(tci, now) != 0) disconnect(tci, now, "WebSocket handshake preparation failed");
            changes |= TCI_CHANGED;
        }
    }
    if ((tci->state == TCI_CONNECTING || tci->state == TCI_HANDSHAKE || tci->state == TCI_WAITING) &&
        now >= tci->deadline) {
        disconnect(tci, now, "connection or initial VFO timeout");
        return changes | TCI_CHANGED;
    }
    if (tci->state < TCI_HANDSHAKE) return changes;
    if (tci->output_pos < tci->output_len) {
        ssize_t n = send(tci->fd, tci->output + tci->output_pos,
                         tci->output_len - tci->output_pos, MSG_NOSIGNAL);
        if (n > 0) tci->output_pos += (size_t)n;
        else if (n == 0 || (errno != EAGAIN && errno != EWOULDBLOCK && errno != EINTR)) {
            disconnect(tci, now, "socket write failed");
            return changes | TCI_CHANGED;
        }
        if (tci->output_pos == tci->output_len) tci->output_pos = tci->output_len = 0;
    }
    for (int reads = 0; reads < 16; reads++) {
        if (tci->input_len == sizeof tci->input) {
            disconnect(tci, now, "input buffer overflow");
            return changes | TCI_CHANGED;
        }
        ssize_t n = recv(tci->fd, tci->input + tci->input_len, sizeof tci->input - tci->input_len, 0);
        if (n == 0) {
            disconnect(tci, now, "server disconnected");
            return changes | TCI_CHANGED;
        }
        if (n < 0) {
            if (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR) break;
            disconnect(tci, now, "socket read failed");
            return changes | TCI_CHANGED;
        }
        tci->input_len += (size_t)n;
        if (tci->state == TCI_HANDSHAKE) {
            int result = parse_handshake(tci, now);
            if (result < 0) {
                disconnect(tci, now, "invalid WebSocket handshake");
                return changes | TCI_CHANGED;
            }
            if (result > 0) changes |= TCI_CHANGED;
        }
        if (tci->state >= TCI_WAITING && parse_frames(tci, vfo, now, &changes) != 0) {
            disconnect(tci, now, "invalid WebSocket frame or server close");
            return changes | TCI_CHANGED;
        }
    }
    if (tci->meter_valid && !tci->meter_dbm && now - tci->meter_at >= METER_STALE_MS) {
        tci->meter_valid = 0;
        changes |= TCI_CHANGED;
    }
    if (tci->ping_pending && now - tci->ping_at >= CONNECT_MS) {
        disconnect(tci, now, "WebSocket ping timeout");
        return changes | TCI_CHANGED;
    }
    if (tci->state >= TCI_WAITING && !tci->ping_pending && now >= tci->next_ping) {
        if (queue_frame(tci, 9, "", 0) != 0) {
            disconnect(tci, now, "cannot send WebSocket ping");
            return changes | TCI_CHANGED;
        }
        tci->ping_pending = 1;
        tci->ping_at = now;
        tci->next_ping = now + 15000;
    }
    if (tci->state >= TCI_WAITING && now >= tci->next_meter) {
        if (send_text(tci, "rx_smeter:0,0;") != 0) {
            disconnect(tci, now, "cannot request S-meter");
            return changes | TCI_CHANGED;
        }
        tci->next_meter = now + METER_MS;
    }
    if (tci->write_pending && now - tci->sent_at >= REQUEST_MS) {
        disconnect(tci, now, "frequency confirmation timeout; reconnecting");
        return changes | TCI_CHANGED;
    }
    if (tci->state == TCI_READY && tci->write_pending && now >= tci->next_confirmation) {
        if (send_text(tci, "vfo:0,0;") != 0) {
            disconnect(tci, now, "cannot request frequency confirmation");
            return changes | TCI_CHANGED;
        }
        tci->confirmation_requested = 1;
        tci->next_confirmation = now + CONFIRM_RETRY_MS;
    }
    return changes;
}
