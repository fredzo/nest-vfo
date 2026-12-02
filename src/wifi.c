#include "wifi.h"

#include <stdio.h>
#include <string.h>

static const char *agent_path = "/org/nestvfo/agent";
static DBusHandlerResult agent_message(DBusConnection *bus, DBusMessage *request, void *data);

static DBusMessage *method(const char *path, const char *interface, const char *name) {
    return dbus_message_new_method_call("net.connman", path, interface, name);
}

static int send_job(Wifi *wifi, DBusMessage *request, WifiJob job, int64_t now) {
    if (!request)
        return -1;
    int timeout = job == WIFI_CONNECT ? 120000 : 20000;
    int sent = dbus_connection_send_with_reply(wifi->bus, request, &wifi->pending, timeout);
    dbus_message_unref(request);
    if (!sent || !wifi->pending)
        return -1;
    wifi->job = job;
    wifi->deadline = now + timeout + 1000;
    return 0;
}

static int send_reply(Wifi *wifi, DBusMessage *reply) {
    if (!reply)
        return -1;
    int sent = dbus_connection_send(wifi->bus, reply, NULL);
    dbus_message_unref(reply);
    return sent ? 0 : -1;
}

int wifi_open(Wifi *wifi, Ui *ui) {
    *wifi = (Wifi){.ui = ui};
    DBusError error;
    dbus_error_init(&error);
    wifi->bus = dbus_bus_get_private(DBUS_BUS_SYSTEM, &error);
    if (!wifi->bus) {
        fprintf(stderr, "nest-vfo: D-Bus unavailable: %s\n", error.name ? error.name : "unknown");
        dbus_error_free(&error);
        return -1;
    }
    dbus_connection_set_exit_on_disconnect(wifi->bus, FALSE);
    if (!dbus_connection_add_filter(wifi->bus, agent_message, wifi, NULL)) {
        fprintf(stderr, "nest-vfo: cannot register D-Bus message filter\n");
        return -1;
    }
    DBusMessage *request = method("/", "net.connman.Manager", "RegisterAgent");
    if (!request || !dbus_message_append_args(request, DBUS_TYPE_OBJECT_PATH, &agent_path, DBUS_TYPE_INVALID)) {
        fprintf(stderr, "nest-vfo: cannot build ConnMan registration\n");
        if (request) dbus_message_unref(request);
        return -1;
    }
    DBusMessage *reply = dbus_connection_send_with_reply_and_block(wifi->bus, request, 3000, &error);
    dbus_message_unref(request);
    if (!reply) {
        fprintf(stderr, "nest-vfo: ConnMan agent registration: %s\n", error.name ? error.name : "unknown");
        dbus_error_free(&error);
        return -1;
    }
    dbus_message_unref(reply);
    return 0;
}

void wifi_cancel(Wifi *wifi, Ui *ui) {
    ui_clear_password(ui);
    if (wifi->pending) {
        if (wifi->job == WIFI_CONNECT) {
            DBusMessage *request = method(wifi->target, "net.connman.Service", "Disconnect");
            if (request) {
                dbus_message_set_no_reply(request, TRUE);
                if (!dbus_connection_send(wifi->bus, request, NULL))
                    fprintf(stderr, "nest-vfo: cannot cancel Wi-Fi connection\n");
                dbus_message_unref(request);
            }
        }
        dbus_pending_call_cancel(wifi->pending);
        dbus_pending_call_unref(wifi->pending);
        wifi->pending = NULL;
    }
    wifi->job = WIFI_IDLE;
}

void wifi_close(Wifi *wifi) {
    if (wifi->pending) {
        dbus_pending_call_cancel(wifi->pending);
        dbus_pending_call_unref(wifi->pending);
    }
    if (wifi->bus) {
        dbus_connection_close(wifi->bus);
        dbus_connection_unref(wifi->bus);
    }
}

unsigned wifi_start(Wifi *wifi, Ui *ui, unsigned action, int64_t now) {
    if (!wifi->bus || !dbus_connection_get_is_connected(wifi->bus)) {
        ui_message(ui, "System network service unavailable");
        return UI_REDRAW;
    }
    if (wifi->pending) {
        fprintf(stderr, "nest-vfo: overlapping Wi-Fi request\n");
        ui_message(ui, "Network operation already running");
        return UI_REDRAW;
    }
    DBusMessage *request;
    WifiJob job;
    if (action & UI_SCAN) {
        request = method("/net/connman/technology/wifi", "net.connman.Technology", "Scan");
        job = WIFI_SCAN;
    } else if (action & UI_CONNECT) {
        snprintf(wifi->target, sizeof wifi->target, "%s", ui->networks[ui->network_selected].service);
        request = method(wifi->target, "net.connman.Service", "Connect");
        job = WIFI_CONNECT;
    } else {
        request = method("/", "net.connman.Manager", "GetServices");
        job = WIFI_REFRESH;
    }
    if (send_job(wifi, request, job, now) != 0) {
        fprintf(stderr, "nest-vfo: cannot send Wi-Fi request\n");
        ui_message(ui, "Could not contact ConnMan");
        return UI_REDRAW;
    }
    return 0;
}

static const char *string_value(DBusMessageIter *value) {
    if (dbus_message_iter_get_arg_type(value) != DBUS_TYPE_STRING &&
        dbus_message_iter_get_arg_type(value) != DBUS_TYPE_OBJECT_PATH)
        return NULL;
    const char *text;
    dbus_message_iter_get_basic(value, &text);
    return text;
}

static int property(DBusMessageIter *dictionary, const char *name, DBusMessageIter *value) {
    DBusMessageIter entry = *dictionary;
    while (dbus_message_iter_get_arg_type(&entry) == DBUS_TYPE_DICT_ENTRY) {
        DBusMessageIter fields;
        dbus_message_iter_recurse(&entry, &fields);
        const char *key = string_value(&fields);
        if (key && strcmp(key, name) == 0) {
            if (!dbus_message_iter_next(&fields) ||
                dbus_message_iter_get_arg_type(&fields) != DBUS_TYPE_VARIANT)
                return 0;
            dbus_message_iter_recurse(&fields, value);
            return 1;
        }
        dbus_message_iter_next(&entry);
    }
    return 0;
}

static const char *string_property(DBusMessageIter *dictionary, const char *name) {
    DBusMessageIter value;
    return property(dictionary, name, &value) ? string_value(&value) : NULL;
}

static int parse_services(Ui *ui, DBusMessage *reply, const char *target, int list) {
    DBusMessageIter root, services;
    if (!dbus_message_iter_init(reply, &root) || dbus_message_iter_get_arg_type(&root) != DBUS_TYPE_ARRAY)
        return -1;
    if (list) ui->network_count = 0;
    snprintf(ui->ssid, sizeof ui->ssid, "Not connected");
    snprintf(ui->address, sizeof ui->address, "No IPv4 address");
    int connected = 0;
    dbus_message_iter_recurse(&root, &services);
    while (dbus_message_iter_get_arg_type(&services) == DBUS_TYPE_STRUCT) {
        DBusMessageIter fields, dictionary;
        dbus_message_iter_recurse(&services, &fields);
        const char *path = string_value(&fields);
        if (!path || !dbus_message_iter_next(&fields) ||
            dbus_message_iter_get_arg_type(&fields) != DBUS_TYPE_ARRAY)
            return -1;
        dbus_message_iter_recurse(&fields, &dictionary);
        const char *type = string_property(&dictionary, "Type");
        const char *name = string_property(&dictionary, "Name");
        const char *state = string_property(&dictionary, "State");
        if (type && name && strcmp(type, "wifi") == 0) {
            if (list && ui->network_count < UI_NETWORK_MAX && strlen(path) < 128) {
                UiNetwork *network = &ui->networks[ui->network_count++];
                snprintf(network->name, sizeof network->name, "%s", name);
                snprintf(network->service, sizeof network->service, "%s", path);
                network->secured = -1;
                DBusMessageIter security, methods;
                if (property(&dictionary, "Security", &security) &&
                    dbus_message_iter_get_arg_type(&security) == DBUS_TYPE_ARRAY) {
                    dbus_message_iter_recurse(&security, &methods);
                    const char *mode;
                    while ((mode = string_value(&methods))) {
                        if (strcmp(mode, "psk") == 0) network->secured = 1;
                        else if (strcmp(mode, "none") == 0) network->secured = 0;
                        dbus_message_iter_next(&methods);
                    }
                }
            }
            if (state && (strcmp(state, "ready") == 0 || strcmp(state, "online") == 0)) {
                snprintf(ui->ssid, sizeof ui->ssid, "%s", name);
                DBusMessageIter ipv4, addresses;
                if (property(&dictionary, "IPv4", &ipv4) &&
                    dbus_message_iter_get_arg_type(&ipv4) == DBUS_TYPE_ARRAY) {
                    dbus_message_iter_recurse(&ipv4, &addresses);
                    const char *address = string_property(&addresses, "Address");
                    if (address && *address) {
                        snprintf(ui->address, sizeof ui->address, "%s", address);
                        if (!target || strcmp(target, path) == 0) connected = 1;
                    }
                }
            }
        }
        dbus_message_iter_next(&services);
    }
    return connected;
}

static int agent_input(Wifi *wifi, Ui *ui, DBusMessage *request) {
    const char *path = NULL;
    DBusMessageIter args, fields, requested;
    if (wifi->job != WIFI_CONNECT || !dbus_message_iter_init(request, &args) ||
        !(path = string_value(&args)) || strcmp(path, wifi->target) != 0 ||
        !dbus_message_iter_next(&args) || dbus_message_iter_get_arg_type(&args) != DBUS_TYPE_ARRAY)
        return send_reply(wifi, dbus_message_new_error(request, "net.connman.Agent.Error.Canceled", "No active request"));
    dbus_message_iter_recurse(&args, &fields);
    if (!property(&fields, "Passphrase", &requested) || ui->password_length < 8)
        return send_reply(wifi, dbus_message_new_error(request, "net.connman.Agent.Error.Canceled", "Unsupported credentials"));
    DBusMessage *reply = dbus_message_new_method_return(request);
    if (!reply) return -1;
    DBusMessageIter root, dictionary, entry, variant;
    dbus_message_iter_init_append(reply, &root);
    const char *key = "Passphrase", *password = ui->password;
    int built = dbus_message_iter_open_container(&root, DBUS_TYPE_ARRAY, "{sv}", &dictionary) &&
        dbus_message_iter_open_container(&dictionary, DBUS_TYPE_DICT_ENTRY, NULL, &entry) &&
        dbus_message_iter_append_basic(&entry, DBUS_TYPE_STRING, &key) &&
        dbus_message_iter_open_container(&entry, DBUS_TYPE_VARIANT, "s", &variant) &&
        dbus_message_iter_append_basic(&variant, DBUS_TYPE_STRING, &password) &&
        dbus_message_iter_close_container(&entry, &variant) &&
        dbus_message_iter_close_container(&dictionary, &entry) &&
        dbus_message_iter_close_container(&root, &dictionary);
    if (!built) {
        dbus_message_unref(reply);
        return -1;
    }
    int sent = send_reply(wifi, reply);
    ui_clear_password(ui);
    return sent;
}

static DBusHandlerResult agent_message(DBusConnection *bus, DBusMessage *request, void *data) {
    (void)bus;
    Wifi *wifi = data;
    if (!dbus_message_has_interface(request, "net.connman.Agent") ||
        !dbus_message_has_path(request, agent_path) ||
        dbus_message_get_type(request) != DBUS_MESSAGE_TYPE_METHOD_CALL)
        return DBUS_HANDLER_RESULT_NOT_YET_HANDLED;
    int sent;
    if (dbus_message_is_method_call(request, "net.connman.Agent", "RequestInput"))
        sent = agent_input(wifi, wifi->ui, request);
    else if (dbus_message_is_method_call(request, "net.connman.Agent", "ReportError"))
        sent = send_reply(wifi, dbus_message_new_error(request, "net.connman.Agent.Error.Canceled", "Connection failed"));
    else if (dbus_message_is_method_call(request, "net.connman.Agent", "Cancel") ||
             dbus_message_is_method_call(request, "net.connman.Agent", "Release"))
        sent = send_reply(wifi, dbus_message_new_method_return(request));
    else {
        fprintf(stderr, "nest-vfo: unsupported ConnMan agent request: %s\n", dbus_message_get_member(request));
        sent = send_reply(wifi, dbus_message_new_error(request, "net.connman.Agent.Error.Canceled", "Unsupported request"));
    }
    if (sent != 0) {
        fprintf(stderr, "nest-vfo: cannot reply to network agent\n");
        wifi->failed = 1;
    }
    return DBUS_HANDLER_RESULT_HANDLED;
}

unsigned wifi_poll(Wifi *wifi, Ui *ui, int64_t now) {
    if (!wifi->bus) return 0;
    if (!dbus_connection_read_write(wifi->bus, 0)) {
        if (wifi->pending) {
            wifi_cancel(wifi, ui);
            ui_message(ui, "Network service disconnected");
            return UI_REDRAW;
        }
        return 0;
    }
    for (int i = 0; i < 32 && dbus_connection_get_dispatch_status(wifi->bus) == DBUS_DISPATCH_DATA_REMAINS; i++)
        dbus_connection_dispatch(wifi->bus);
    if (wifi->failed) {
        wifi->failed = 0;
        wifi_cancel(wifi, ui);
        ui_message(ui, "Network agent failed");
        return UI_REDRAW;
    }
    if (!wifi->pending) return 0;
    if (now >= wifi->deadline) {
        fprintf(stderr, "nest-vfo: Wi-Fi operation timed out\n");
        wifi_cancel(wifi, ui);
        ui_message(ui, "Wi-Fi operation timed out");
        return UI_REDRAW;
    }
    if (!dbus_pending_call_get_completed(wifi->pending)) return 0;
    DBusMessage *reply = dbus_pending_call_steal_reply(wifi->pending);
    dbus_pending_call_unref(wifi->pending);
    wifi->pending = NULL;
    WifiJob job = wifi->job;
    wifi->job = WIFI_IDLE;
    const char *error = reply ? dbus_message_get_error_name(reply) : "NoReply";
    if (error && !(job == WIFI_CONNECT && strcmp(error, "net.connman.Error.AlreadyConnected") == 0)) {
        fprintf(stderr, "nest-vfo: Wi-Fi error: %s\n", error);
        ui_message(ui, "Wi-Fi failed. Check key / network.");
        if (reply) dbus_message_unref(reply);
        return UI_REDRAW;
    }
    unsigned actions = 0;
    if (job == WIFI_SCAN || job == WIFI_CONNECT) {
        if (job == WIFI_CONNECT) ui_clear_password(ui);
        if (send_job(wifi, method("/", "net.connman.Manager", "GetServices"),
                     job == WIFI_SCAN ? WIFI_LIST : WIFI_VERIFY, now) != 0) {
            fprintf(stderr, "nest-vfo: cannot verify Wi-Fi operation\n");
            ui_message(ui, "Could not read network state");
            actions = UI_REDRAW;
        }
    } else {
        int connected = parse_services(ui, reply, job == WIFI_VERIFY ? wifi->target : NULL, job == WIFI_LIST);
        if (connected < 0) {
            fprintf(stderr, "nest-vfo: invalid ConnMan service response\n");
            ui_message(ui, "Invalid network service response");
        } else if (job == WIFI_LIST) {
            ui->screen = UI_WIFI_LIST;
            ui->selected = 0;
            if (!ui->network_count) ui_message(ui, "No visible Wi-Fi networks");
        } else if (job == WIFI_VERIFY) {
            ui_message(ui, connected ? "Connected. See Wi-Fi for new IP." : "No connection / IPv4 address");
        }
        actions = UI_REDRAW;
    }
    if (reply) dbus_message_unref(reply);
    return actions;
}
