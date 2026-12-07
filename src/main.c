#define _POSIX_C_SOURCE 200809L
#define _DEFAULT_SOURCE
#include "vfo.h"
#include "ui.h"

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef VFO_DEVICE
#include "wifi.h"
#include "tci.h"
#include <dirent.h>
#include <fcntl.h>
#include <linux/fb.h>
#include <linux/input.h>
#include <linux/kd.h>
#include <poll.h>
#include <signal.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <sys/reboot.h>
#include <sys/stat.h>
#include <sys/utsname.h>
#include <time.h>
#include <unistd.h>

// evdev uses the 32-bit kernel timeval, not musl's 64-bit time_t.
typedef struct {
    uint32_t seconds, microseconds;
    uint16_t type, code;
    int32_t value;
} NestEvent;
_Static_assert(sizeof(NestEvent) == 16, "Nest evdev ABI");

#define FRAME_MS 20

typedef struct {
    struct pollfd poll;
    int ring, button, dropped;
} Input;

typedef struct {
    int fd, tty, tty_mode, page, pages;
    struct fb_var_screeninfo var;
    struct fb_fix_screeninfo fix;
    unsigned char *memory;
    size_t size;
} Display;

static volatile sig_atomic_t stopping;
static const char *state_path = "/media/user-config/nest-vfo/state";
static const char *settings_path = "/media/user-config/nest-vfo/settings";
static const char *tci_path = "/media/user-config/nest-vfo/tci";

static int64_t now_ms(void) {
    struct timespec time;
    if (clock_gettime(CLOCK_MONOTONIC, &time) != 0) {
        perror("nest-vfo: clock");
        exit(1);
    }
    return (int64_t)time.tv_sec * 1000 + time.tv_nsec / 1000000;
}

static void signal_stop(int number) {
    (void)number;
    stopping = 1;
}

static int bit(const unsigned long *bits, unsigned code) {
    return (bits[code / (8 * sizeof(unsigned long))] >> (code % (8 * sizeof(unsigned long)))) & 1;
}

static int open_inputs(Input *inputs, int capacity) {
    DIR *directory = opendir("/dev/input");
    if (!directory) {
        perror("nest-vfo: /dev/input");
        return -1;
    }
    int count = 0, rings = 0, buttons = 0;
    struct dirent *entry;
    while ((entry = readdir(directory))) {
        if (strncmp(entry->d_name, "event", 5) != 0)
            continue;
        char path[300];
        snprintf(path, sizeof path, "/dev/input/%s", entry->d_name);
        int fd = open(path, O_RDONLY | O_NONBLOCK | O_CLOEXEC);
        if (fd < 0) {
            perror(path);
            count = -1;
            break;
        }
        unsigned long relative[8] = {0}, keys[32] = {0};
        if (ioctl(fd, EVIOCGBIT(EV_REL, sizeof relative), relative) < 0 ||
            ioctl(fd, EVIOCGBIT(EV_KEY, sizeof keys), keys) < 0) {
            perror("nest-vfo: input capabilities");
            close(fd);
            count = -1;
            break;
        }
        int ring = bit(relative, REL_DIAL), button = bit(keys, KEY_ENTER);
        if (!ring && !button) {
            close(fd);
            continue;
        }
        if (count == capacity || ioctl(fd, EVIOCGRAB, 1) != 0) {
            fprintf(stderr, "nest-vfo: cannot grab %s: %s\n", path, strerror(errno));
            close(fd);
            count = -1;
            break;
        }
        int clock = CLOCK_MONOTONIC;
        if (ioctl(fd, EVIOCSCLOCKID, &clock) != 0) {
            perror("nest-vfo: monotonic input clock");
            close(fd);
            count = -1;
            break;
        }
        inputs[count++] = (Input){.poll = {.fd = fd, .events = POLLIN}, .ring = ring, .button = button};
        rings += ring;
        buttons += button;
        fprintf(stderr, "nest-vfo: input %s ring=%d button=%d\n", path, ring, button);
    }
    closedir(directory);
    if (count < 0 || !rings || !buttons) {
        fprintf(stderr, "nest-vfo: ring and button are both required\n");
        return -1;
    }
    return count;
}

static int open_display(Display *display) {
    display->fd = open("/dev/fb0", O_RDWR | O_CLOEXEC);
    display->tty = -1;
    if (display->fd < 0 ||
        ioctl(display->fd, FBIOGET_VSCREENINFO, &display->var) != 0 ||
        ioctl(display->fd, FBIOGET_FSCREENINFO, &display->fix) != 0) {
        perror("nest-vfo: framebuffer info");
        return -1;
    }
    struct fb_var_screeninfo *var = &display->var;
    if (var->xres != 480 || var->yres != 640 || var->bits_per_pixel != 32 ||
        var->red.offset != 16 || var->green.offset != 8 || var->blue.offset != 0 ||
        var->red.length != 8 || var->green.length != 8 || var->blue.length != 8 ||
        display->fix.line_length < var->xres * 4 ||
        display->fix.smem_len < (size_t)display->fix.line_length * var->yres_virtual) {
        fprintf(stderr, "nest-vfo: unsupported framebuffer %ux%u, %u bpp\n",
                var->xres, var->yres, var->bits_per_pixel);
        return -1;
    }
    display->size = (size_t)display->fix.line_length * var->yres_virtual;
    display->memory = mmap(NULL, display->size, PROT_READ | PROT_WRITE, MAP_SHARED, display->fd, 0);
    if (display->memory == MAP_FAILED) {
        perror("nest-vfo: framebuffer mmap");
        display->memory = NULL;
        return -1;
    }
    display->pages = var->yres_virtual >= var->yres * 2 ? 2 : 1;
    display->page = var->yoffset / var->yres;
    if (display->page >= display->pages)
        display->page = 0;
    memset(display->memory, 0, display->size);
    if (ioctl(display->fd, FBIOBLANK, FB_BLANK_UNBLANK) != 0) {
        perror("nest-vfo: unblank");
        return -1;
    }
    display->tty = open("/dev/tty0", O_RDWR | O_CLOEXEC);
    if (display->tty < 0 || ioctl(display->tty, KDGETMODE, &display->tty_mode) != 0 ||
        ioctl(display->tty, KDSETMODE, KD_GRAPHICS) != 0) {
        perror("nest-vfo: console graphics mode");
        return -1;
    }
    fprintf(stderr, "nest-vfo: display %ux%u stride=%u pages=%d\n", var->xres, var->yres,
            display->fix.line_length, display->pages);
    return 0;
}

static int set_light(const Ui *ui) {
    const char *path = "/sys/class/backlight/1-0063/brightness";
    FILE *file = fopen(path, "w");
    if (!file) {
        perror(path);
        return -1;
    }
    int written = fprintf(file, "%u\n", ui->asleep ? 0 : ui_brightness[ui->brightness_index]);
    int closed = fclose(file);
    if (written < 0 || closed != 0) {
        perror("nest-vfo: backlight");
        return -1;
    }
    return 0;
}

static int present(Display *display, const uint32_t *pixels, const UiRect *rects, unsigned count) {
    // The back page still shows the frame before last, so it also needs the previous areas.
    static UiRect previous[UI_RECTS] = {{0, 0, VFO_FACE, VFO_FACE}};
    static unsigned previous_count = 1;
    if (!count) return 0;
    int back = display->pages == 2 ? 1 - display->page : 0;
    unsigned char *base = display->memory + (size_t)back * display->var.yres * display->fix.line_length;
    for (int pass = display->pages == 2 ? 1 : 0; pass >= 0; pass--) {
        const UiRect *list = pass ? previous : rects;
        for (unsigned i = 0; i < (pass ? previous_count : count); i++)
            for (int u = list[i].x; u < list[i].x + list[i].width; u++) {
                // The gen 3 panel is mounted sideways; only its top 480x480 is visible.
                uint32_t *row = (uint32_t *)(base + (size_t)u * display->fix.line_length);
                for (int v = list[i].y; v < list[i].y + list[i].height; v++)
                    row[VFO_FACE - 1 - v] = pixels[v * VFO_FACE + u];
            }
    }
    memcpy(previous, rects, count * sizeof *rects);
    previous_count = count;
    if (display->pages == 2) {
        display->var.yoffset = (unsigned)back * display->var.yres;
        if (ioctl(display->fd, FBIOPAN_DISPLAY, &display->var) != 0) {
            perror("nest-vfo: framebuffer pan");
            return -1;
        }
        display->page = back;
    }
    return 0;
}

static int load_state(Vfo *vfo) {
    FILE *file = fopen(state_path, "r");
    if (!file) {
        if (errno == ENOENT) {
            fprintf(stderr, "nest-vfo: no saved state; starting at 7.162.000\n");
            return 0;
        }
        perror(state_path);
        return -1;
    }
    long long frequency;
    unsigned step;
    char extra;
    int fields = fscanf(file, "%lld %u %c", &frequency, &step, &extra);
    int closed = fclose(file);
    if (fields != 2 || closed != 0 || vfo_restore(vfo, frequency, step) != 0) {
        fprintf(stderr, "nest-vfo: invalid saved state in %s\n", state_path);
        return -1;
    }
    return 0;
}

static int save_text(const char *path, const char *text) {
    char temporary[512];
    if (snprintf(temporary, sizeof temporary, "%s.tmp", path) >= (int)sizeof temporary) {
        fprintf(stderr, "nest-vfo: state path too long\n");
        return -1;
    }
    FILE *file = fopen(temporary, "w");
    if (!file) {
        perror(temporary);
        return -1;
    }
    int failed = fchmod(fileno(file), 0600) != 0 || fputs(text, file) == EOF;
    if (fflush(file) != 0 || fsync(fileno(file)) != 0)
        failed = 1;
    if (fclose(file) != 0)
        failed = 1;
    if (failed || rename(temporary, path) != 0) {
        perror("nest-vfo: save state");
        unlink(temporary);
        return -1;
    }
    return 0;
}

static int write_state(const Vfo *vfo) {
    char text[80];
    snprintf(text, sizeof text, "%lld %u\n", (long long)vfo->frequency, vfo->step_index);
    return save_text(state_path, text);
}

static int write_settings(const Ui *ui) {
    char text[80];
    snprintf(text, sizeof text, "%u %u\n", ui_sleep_seconds[ui->sleep_index], ui_brightness[ui->brightness_index]);
    return save_text(settings_path, text);
}

static int load_settings(Ui *ui) {
    FILE *file = fopen(settings_path, "r");
    if (!file) {
        if (errno == ENOENT) {
            fprintf(stderr, "nest-vfo: no display settings; sleep=30s, brightness=900\n");
            return 0;
        }
        perror(settings_path);
        return -1;
    }
    unsigned seconds, brightness;
    char extra;
    int fields = fscanf(file, "%u %u %c", &seconds, &brightness, &extra);
    int closed = fclose(file);
    if (fields != 2 || closed != 0 || ui_restore(ui, seconds, brightness) != 0) {
        fprintf(stderr, "nest-vfo: invalid display settings in %s\n", settings_path);
        return -1;
    }
    return 0;
}

static void json_text(const char *source, char text[256]) {
    char *p = text;
    for (const unsigned char *s = (const unsigned char *)source; *s; s++) {
        if (*s < 32 || *s == '"' || *s == '\\') {
            snprintf(p, 7, "\\u%04x", *s);
            p += 6;
        } else *p++ = (char)*s;
    }
    *p = 0;
}

static int write_status(const Vfo *vfo, const Ui *ui, const Tci *tci,
                        unsigned long rotations, unsigned long clicks, int64_t counts,
                        unsigned long frames, int64_t frame_ms) {
    const char *temporary = "/var/run/nest-vfo/status.tmp";
    FILE *file = fopen(temporary, "w");
    if (!file) {
        perror(temporary);
        return -1;
    }
    char ssid[256], address[256];
    json_text(ui->ssid, ssid);
    json_text(ui->address, address);
    int written = fprintf(file,
        "{\"frequency_hz\":%lld,\"step_hz\":%d,\"ring_events\":%lu,\"clicks\":%lu,"
        "\"raw_counts\":%lld,\"frames\":%lu,\"render_ms\":%lld,\"radio_connected\":null,"
        "\"tci_state\":\"%s\",\"tci_frequency_synced\":%s,\"smeter\":",
        (long long)vfo->frequency, vfo_steps[vfo->step_index], rotations, clicks,
        (long long)counts, frames, (long long)frame_ms, tci_state_text(tci),
        tci->state == TCI_READY ? "true" : "false");
    if (tci->meter_valid) written |= fprintf(file, "%.1f", tci->meter) < 0 ? -1 : 0;
    else written |= fputs("null", file) == EOF ? -1 : 0;
    written |= fprintf(file,
        ","
        "\"screen\":\"%s\",\"asleep\":%s,\"sleep_seconds\":%u,\"brightness\":%u,"
        "\"selection\":%u,\"visible_networks\":%u,\"wifi_ssid\":\"%s\",\"ipv4\":\"%s\"}\n",
        ui_title(ui), ui->asleep ? "true" : "false",
        ui_sleep_seconds[ui->sleep_index], ui_brightness[ui->brightness_index],
        ui->selected, ui->network_count, ssid, address) < 0 ? -1 : 0;
    int closed = fclose(file);
    if (written < 0 || closed != 0 || rename(temporary, "/var/run/nest-vfo/status") != 0) {
        perror("nest-vfo: status");
        return -1;
    }
    return 0;
}

static int load_tci(Tci *tci) {
    FILE *file = fopen(tci_path, "r");
    if (!file) {
        if (errno == ENOENT) {
            fprintf(stderr, "nest-vfo: TCI not configured\n");
            return 0;
        }
        perror(tci_path);
        return -1;
    }
    char host[16], extra;
    unsigned port;
    int fields = fscanf(file, "%15s %u %c", host, &port, &extra);
    int closed = fclose(file);
    if (fields != 2 || closed != 0 || tci_configure(tci, host, port, now_ms()) != 0) {
        fprintf(stderr, "nest-vfo: invalid or unavailable TCI configuration in %s\n", tci_path);
        tci->state = TCI_ERROR;
        return 0;
    }
    return 0;
}

static int run_device(Vfo *vfo) {
    int log = open("/var/run/nest-vfo/log", O_WRONLY | O_APPEND | O_CREAT | O_CLOEXEC, 0600);
    if (log < 0 || dup2(log, STDERR_FILENO) < 0) {
        perror("nest-vfo: open log");
        if (log >= 0)
            if (log != STDERR_FILENO)
                close(log);
        return 1;
    }
    close(log);
    Input inputs[8] = {0};
    Ui ui;
    ui_init(&ui, now_ms());
    Wifi wifi = {0};
    Tci tci;
    tci_init(&tci);
    Display display = {.fd = -1, .tty = -1};
    int result = 1, count = -1;
    uint32_t *pixels = malloc(VFO_FACE * VFO_FACE * sizeof *pixels);
    if (!pixels) {
        perror("nest-vfo: render buffer");
        goto cleanup;
    }
    if (load_state(vfo) != 0 || load_settings(&ui) != 0 || load_tci(&tci) != 0 ||
        open_display(&display) != 0 || set_light(&ui) != 0)
        goto cleanup;
    snprintf(ui.tci_status, sizeof ui.tci_status, "%s", tci_state_text(&tci));
    count = open_inputs(inputs, 8);
    if (count < 0)
        goto cleanup;
    if (wifi_open(&wifi, &ui) != 0)
        goto cleanup;
    wifi_start(&wifi, &ui, UI_REFRESH, now_ms());
    struct sigaction action = {.sa_handler = signal_stop};
    sigemptyset(&action.sa_mask);
    if (sigaction(SIGTERM, &action, NULL) != 0 || sigaction(SIGINT, &action, NULL) != 0) {
        perror("nest-vfo: signals");
        goto cleanup;
    }
    unsigned long rotations = 0, clicks = 0, frames = 0;
    int64_t raw_counts = 0, changed_at = now_ms(), rendered_at = 0, frame_ms = 0;
    int dirty = 1, save_pending = 1, tci_power_save_off = 0;
    while (!stopping) {
        struct pollfd descriptors[9];
        for (int i = 0; i < count; i++)
            descriptors[i] = inputs[i].poll;
        nfds_t watched = (nfds_t)count;
        if (tci.fd >= 0 && tci.state >= TCI_HANDSHAKE)
            descriptors[watched++] = (struct pollfd){.fd = tci.fd, .events = POLLIN};
        int timeout = 33;
        if (dirty || ui.meter_display != ui_ring_target(&ui)) {
            int64_t wait = FRAME_MS - (now_ms() - rendered_at);
            timeout = wait < 0 ? 0 : wait > 33 ? 33 : (int)wait;
        }
        int ready = poll(descriptors, watched, timeout);
        if (ready < 0 && errno != EINTR) {
            perror("nest-vfo: input poll");
            goto cleanup;
        }
        unsigned actions = 0;
        int activity = 0;
        unsigned tci_changes = 0;
        for (int i = 0; i < count && ready > 0; i++) {
            Input *input = &inputs[i];
            if (descriptors[i].revents & (POLLERR | POLLHUP | POLLNVAL)) {
                fprintf(stderr, "nest-vfo: input device disconnected\n");
                goto cleanup;
            }
            if (!(descriptors[i].revents & POLLIN))
                continue;
            NestEvent event;
            ssize_t bytes;
            while ((bytes = read(input->poll.fd, &event, sizeof event)) == sizeof event) {
                int64_t event_at = (int64_t)event.seconds * 1000 + event.microseconds / 1000;
                if (event.type == EV_SYN && event.code == SYN_DROPPED) {
                    fprintf(stderr, "nest-vfo: input overflow; discarding partial ring movement\n");
                    input->dropped = 1;
                    ui_drop_input(&ui, vfo);
                    continue;
                }
                if (input->dropped) {
                    if (event.type == EV_SYN && event.code == SYN_REPORT)
                        input->dropped = 0;
                    continue;
                }
                if (input->ring && event.type == EV_REL && event.code == REL_DIAL) {
                    rotations++;
                    raw_counts += event.value;
                    int64_t frequency_before = vfo->frequency;
                    actions |= ui_turn(&ui, vfo, event.value, event_at);
                    tci_changes |= tci_local_frequency(&tci, frequency_before, vfo->frequency,
                                                       vfo_steps[vfo->step_index], now_ms());
                    activity |= event.value != 0;
                }
                if (input->button && event.type == EV_KEY && event.code == KEY_ENTER) {
                    actions |= ui_button(&ui, vfo, event.value, event_at);
                    if (event.value == 0) clicks++;
                    activity |= event.value == 0 || event.value == 1;
                }
            }
            if (bytes != -1 || (errno != EAGAIN && errno != EINTR)) {
                fprintf(stderr, "nest-vfo: invalid input read: %zd (%s)\n", bytes, strerror(errno));
                goto cleanup;
            }
        }
        actions |= ui_tick(&ui, now_ms());
        tci_changes |= tci_tick(&tci, vfo, now_ms());
        if (tci.state >= TCI_WAITING && !tci_power_save_off) {
            // Wi-Fi power save batches incoming TCI frames on DTIM beacons.
            if (system("/usr/sbin/iw dev wlan0 set power_save off") != 0)
                fprintf(stderr, "nest-vfo: cannot disable Wi-Fi power save\n");
            tci_power_save_off = 1;
        } else if (tci.state < TCI_WAITING) {
            tci_power_save_off = 0;
        }
        if (tci_changes & TCI_CHANGED) {
            snprintf(ui.tci_status, sizeof ui.tci_status, "%s", tci_state_text(&tci));
            ui_meter(&ui, tci.meter_valid, tci.meter_dbm, tci.meter, now_ms());
            ui.radio = tci.radio;
            actions |= UI_REDRAW;
        }
        if (tci_changes & TCI_FREQUENCY) actions |= UI_SAVE_VFO;
        if (actions & UI_CANCEL) {
            vfo->ring_remainder = 0;
            wifi_cancel(&wifi, &ui);
        }
        if (actions & UI_REFRESH) {
            struct utsname system;
            if (uname(&system) != 0) {
                perror("nest-vfo: system information");
                goto cleanup;
            }
            snprintf(ui.hostname, sizeof ui.hostname, "%.39s", system.nodename);
            snprintf(ui.kernel, sizeof ui.kernel, "%.39s", system.release);
        }
        if (actions & (UI_SCAN | UI_CONNECT | UI_REFRESH))
            actions |= wifi_start(&wifi, &ui, actions, now_ms());
        actions |= wifi_poll(&wifi, &ui, now_ms());
        if (actions & UI_LIGHT)
            if (set_light(&ui) != 0) goto cleanup;
        if (actions & UI_SAVE_SETTINGS)
            if (write_settings(&ui) != 0) goto cleanup;
        if (actions & UI_RESTART) {
            if (write_state(vfo) != 0 || write_settings(&ui) != 0) goto cleanup;
            sync();
            if (reboot(RB_AUTOBOOT) != 0) {
                perror("nest-vfo: reboot");
                ui_message(&ui, "Restart failed; see runtime log");
                actions |= UI_REDRAW;
            }
        }
        if (actions & UI_SAVE_VFO) {
            save_pending = 1;
            changed_at = now_ms();
        }
        if (actions & UI_REDRAW) dirty = 1;
        int64_t time = now_ms();
        if (dirty && time - rendered_at >= FRAME_MS) {
            int64_t started = now_ms();
            UiRect rects[UI_RECTS];
            unsigned areas = ui_render(&ui, vfo, pixels, rects);
            if (present(&display, pixels, rects, areas) != 0)
                goto cleanup;
            frame_ms = now_ms() - started;
            frames++;
            rendered_at = now_ms();
            dirty = 0;
            activity = 1;
        }
        if ((activity || actions) && write_status(vfo, &ui, &tci, rotations, clicks, raw_counts, frames, frame_ms) != 0)
            goto cleanup;
        if (save_pending && now_ms() - changed_at >= 5000) {
            if (write_state(vfo) != 0)
                goto cleanup;
            save_pending = 0;
        }
    }
    result = write_state(vfo) == 0 && write_settings(&ui) == 0 ? 0 : 1;
cleanup:
    ui_clear_password(&ui);
    tci_close(&tci);
    wifi_close(&wifi);
    for (int i = 0; i < 8; i++)
        if (inputs[i].poll.fd > 0)
            close(inputs[i].poll.fd);
    if (display.memory)
        munmap(display.memory, display.size);
    if (display.fd >= 0)
        close(display.fd);
    if (display.tty >= 0) {
        if (ioctl(display.tty, KDSETMODE, display.tty_mode) != 0)
            perror("nest-vfo: restore console mode");
        close(display.tty);
    }
    free(pixels);
    return result;
}
#endif

static int preview(const Vfo *vfo, const char *path, int mode) {
    uint32_t *pixels = malloc(VFO_FACE * VFO_FACE * sizeof *pixels);
    if (!pixels) {
        perror("nest-vfo: preview allocation");
        return 1;
    }
    Ui ui;
    ui_init(&ui, 0);
    if (mode == 1) ui.screen = UI_SETTINGS;
    if (mode >= 2) {
        // Demo radio data for layout previews.
        Radio *radio = &ui.radio;
        snprintf(ui.tci_status, sizeof ui.tci_status, "ONLINE");
        snprintf(radio->model, sizeof radio->model, "Icom IC-7300");
        snprintf(radio->mode, sizeof radio->mode, "LSB");
        radio->vfo = 'A';
        radio->squelch_open = 1;
        radio->filter = 2;
        radio->filter_width = 2400;
        radio->split = 0;
        radio->tuner = 1;
        radio->drive = 100;
        ui_meter(&ui, 1, 1, -79, 0);
        radio->transmitting = radio->tx_valid = mode == 3;
        radio->power = 120;
        radio->swr = 1.3;
        radio->alc = 0.6;
        radio->compression = 12;
        radio->current = 19.5;
        ui.meter_display = ui_ring_target(&ui);
    }
    ui_render(&ui, vfo, pixels, NULL);
    FILE *file = fopen(path, "wb");
    if (!file) {
        perror(path);
        free(pixels);
        return 1;
    }
    int failed = fprintf(file, "P6\n480 480\n255\n") < 0;
    for (int i = 0; i < VFO_FACE * VFO_FACE && !failed; i++) {
        unsigned char color[3] = {pixels[i] >> 16, pixels[i] >> 8, pixels[i]};
        failed = fwrite(color, 1, 3, file) != 3;
    }
    if (fclose(file) != 0)
        failed = 1;
    free(pixels);
    if (failed)
        perror("nest-vfo: preview write");
    return failed;
}

int main(int argc, char **argv) {
    Vfo vfo;
    vfo_init(&vfo);
    if (argc == 3 && strcmp(argv[1], "--preview") == 0)
        return preview(&vfo, argv[2], 0);
    if (argc == 3 && strcmp(argv[1], "--preview-settings") == 0)
        return preview(&vfo, argv[2], 1);
    if (argc == 3 && strcmp(argv[1], "--preview-rx") == 0)
        return preview(&vfo, argv[2], 2);
    if (argc == 3 && strcmp(argv[1], "--preview-tx") == 0)
        return preview(&vfo, argv[2], 3);
#ifdef VFO_DEVICE
    if (argc == 2 && strcmp(argv[1], "--check-system") == 0) {
        int major, minor, patch;
        dbus_get_version(&major, &minor, &patch);
        printf("nest-vfo: system libdbus %d.%d.%d\n", major, minor, patch);
        return 0;
    }
    if (argc == 1)
        return run_device(&vfo);
#endif
    fprintf(stderr, "Usage: %s [--preview | --preview-settings | --preview-rx | --preview-tx FILE.ppm]\n", argv[0]);
    return 2;
}
