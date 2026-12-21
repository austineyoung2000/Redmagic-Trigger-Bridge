#define _GNU_SOURCE

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <linux/input.h>
#include <linux/uinput.h>
#include <poll.h>
#include <signal.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/stat.h>
#include <sys/system_properties.h>
#include <sys/types.h>
#include <time.h>
#include <unistd.h>

#define DEVICE_MODEL "NX809J"
#define SAR0_NAME "nubia_tgk_aw_sar0_ch0"
#define SAR1_NAME "nubia_tgk_aw_sar1_ch0"
#define TOUCH_NAME "synaptics_tcm_touch"
#define SAR0_MODE "/sys/class/leds/sar0/mode_operation"
#define SAR1_MODE "/sys/class/leds/sar1/mode_operation"
#define HAPTIC_DURATION "/sys/class/leds/zte_vibrator/duration"
#define HAPTIC_DURATION_AW "/sys/class/leds/zte_vibrator/duration_aw"
#define HAPTIC_ACTIVATE_AW "/sys/class/leds/zte_vibrator/activate_aw"
#define HAPTIC_GAIN "/sys/class/leds/zte_vibrator/gain"
#define HAPTIC_ACTIVATE "/sys/class/leds/zte_vibrator/activate"
#define CONFIG_PATH "/data/adb/redmagic_trigger_bridge/config.conf"
#define ACTIVE_PATH "/data/adb/redmagic_trigger_bridge/active"
#define READY_PATH "/data/adb/redmagic_trigger_bridge/ready"
#define NORMALIZED_MAX 10000
#define DEFAULT_HAPTIC_GAIN 150
#define DEFAULT_HAPTIC_DURATION_MS 100
#define MINIMUM_HAPTIC_GAP_MS 90
#define SLOT_LEFT 0
#define SLOT_RIGHT 1
#define TRIGGER_SLOT_COUNT 2
#define MAX_PHYSICAL_SLOTS 32

struct point {
    int x;
    int y;
};

struct config {
    bool enabled;
    bool grab_devices;
    bool swap_triggers;
    bool haptics_enabled;
    int haptic_gain;
    int haptic_duration_ms;
    struct point targets[4][2];
};

struct bridge {
    int sar0_fd;
    int sar1_fd;
    int touch_fd;
    int uinput_fd;
    int x_max;
    int y_max;
    bool down[2];
    bool physical_down[MAX_PHYSICAL_SLOTS];
    int physical_tracking_id[MAX_PHYSICAL_SLOTS];
    int physical_x[MAX_PHYSICAL_SLOTS];
    int physical_y[MAX_PHYSICAL_SLOTS];
    bool physical_x_valid[MAX_PHYSICAL_SLOTS];
    bool physical_y_valid[MAX_PHYSICAL_SLOTS];
    int physical_slot;
    int physical_slot_count;
    int virtual_slot;
    bool physical_touch_down;
    bool combined_touch_down;
    bool active;
    bool sar0_grabbed;
    bool sar1_grabbed;
    bool touch_grabbed;
    bool haptics_available;
    bool custom_haptics;
    const char *pending_haptic_stop;
    int64_t haptic_stop_at_ms;
    int64_t last_haptic_ms;
    int original_mode[2];
    bool original_mode_valid[2];
    int tracking_id[2];
    struct config config;
};

static volatile sig_atomic_t stop_requested;
static volatile sig_atomic_t reload_requested;
static bool virtual_write_failed;

static void handle_stop_signal(int signal_number) {
    (void)signal_number;
    stop_requested = 1;
}

static void handle_reload_signal(int signal_number) {
    (void)signal_number;
    reload_requested = 1;
}

static void log_message(const char *level, const char *message) {
    time_t now = time(NULL);
    struct tm local_time;
    char timestamp[32] = {0};

    localtime_r(&now, &local_time);
    strftime(timestamp, sizeof(timestamp), "%Y-%m-%d %H:%M:%S", &local_time);
    fprintf(stderr, "%s [%s] %s\n", timestamp, level, message);
}

static bool read_line(const char *path, char *buffer, size_t size) {
    FILE *file = fopen(path, "re");
    if (file == NULL) {
        return false;
    }

    bool ok = fgets(buffer, (int)size, file) != NULL;
    fclose(file);
    if (!ok) {
        return false;
    }

    buffer[strcspn(buffer, "\r\n")] = '\0';
    return true;
}

static bool is_supported_device(void) {
    char model[PROP_VALUE_MAX] = {0};
    char device[PROP_VALUE_MAX] = {0};

    __system_property_get("ro.product.model", model);
    __system_property_get("ro.product.device", device);
    return strcmp(model, DEVICE_MODEL) == 0 || strcmp(device, DEVICE_MODEL) == 0;
}

static int find_input_device(const char *wanted_name) {
    DIR *directory = opendir("/sys/class/input");
    if (directory == NULL) {
        return -1;
    }

    int result = -1;
    struct dirent *entry;
    while ((entry = readdir(directory)) != NULL) {
        if (strncmp(entry->d_name, "event", 5) != 0) {
            continue;
        }

        char name_path[PATH_MAX];
        char event_name[128];
        int written = snprintf(name_path, sizeof(name_path),
                               "/sys/class/input/%s/device/name", entry->d_name);
        if (written < 0 || (size_t)written >= sizeof(name_path) ||
            !read_line(name_path, event_name, sizeof(event_name)) ||
            strcmp(event_name, wanted_name) != 0) {
            continue;
        }

        char device_path[PATH_MAX];
        written = snprintf(device_path, sizeof(device_path),
                           "/dev/input/%s", entry->d_name);
        if (written < 0 || (size_t)written >= sizeof(device_path)) {
            continue;
        }

        result = open(device_path, O_RDONLY | O_CLOEXEC | O_NONBLOCK);
        if (result >= 0) {
            break;
        }
    }

    closedir(directory);
    return result;
}

static int clamp_normalized(long value) {
    if (value < 0) {
        return 0;
    }
    if (value > NORMALIZED_MAX) {
        return NORMALIZED_MAX;
    }
    return (int)value;
}

static int clamp_value(long value, int minimum, int maximum) {
    if (value < minimum) {
        return minimum;
    }
    if (value > maximum) {
        return maximum;
    }
    return (int)value;
}

static void default_config(struct config *config) {
    memset(config, 0, sizeof(*config));
    config->enabled = true;
    config->grab_devices = true;
    config->haptics_enabled = true;
    config->haptic_gain = DEFAULT_HAPTIC_GAIN;
    config->haptic_duration_ms = DEFAULT_HAPTIC_DURATION_MS;

    for (int rotation = 0; rotation < 4; ++rotation) {
        config->targets[rotation][SLOT_LEFT] = (struct point){2500, 5000};
        config->targets[rotation][SLOT_RIGHT] = (struct point){7500, 5000};
    }
}

static void set_config_value(struct config *config, const char *key, long value) {
    if (strcmp(key, "enabled") == 0) {
        config->enabled = value != 0;
        return;
    }
    if (strcmp(key, "grab_devices") == 0) {
        config->grab_devices = value != 0;
        return;
    }
    if (strcmp(key, "swap_triggers") == 0) {
        config->swap_triggers = value != 0;
        return;
    }
    if (strcmp(key, "haptics_enabled") == 0) {
        config->haptics_enabled = value != 0;
        return;
    }
    if (strcmp(key, "haptic_gain") == 0) {
        config->haptic_gain = clamp_value(value, 1, 255);
        return;
    }
    if (strcmp(key, "haptic_duration_ms") == 0) {
        config->haptic_duration_ms = clamp_value(value, 1, 1000);
        return;
    }

    for (int rotation = 0; rotation < 4; ++rotation) {
        for (int slot = 0; slot < 2; ++slot) {
            char expected[48];
            const char *side = slot == SLOT_LEFT ? "left" : "right";
            snprintf(expected, sizeof(expected), "rot%d_%s_x", rotation, side);
            if (strcmp(key, expected) == 0) {
                config->targets[rotation][slot].x = clamp_normalized(value);
                return;
            }
            snprintf(expected, sizeof(expected), "rot%d_%s_y", rotation, side);
            if (strcmp(key, expected) == 0) {
                config->targets[rotation][slot].y = clamp_normalized(value);
                return;
            }
        }
    }
}

static void load_config(struct config *config) {
    default_config(config);
    FILE *file = fopen(CONFIG_PATH, "re");
    if (file == NULL) {
        log_message("WARN", "configuration unavailable; using safe defaults");
        return;
    }

    char line[160];
    while (fgets(line, sizeof(line), file) != NULL) {
        char *cursor = line;
        while (*cursor == ' ' || *cursor == '\t') {
            ++cursor;
        }
        if (*cursor == '#' || *cursor == '\n' || *cursor == '\0') {
            continue;
        }

        char *equals = strchr(cursor, '=');
        if (equals == NULL) {
            continue;
        }
        *equals = '\0';
        char *value_text = equals + 1;
        cursor[strcspn(cursor, " \t\r\n")] = '\0';

        errno = 0;
        char *end = NULL;
        long value = strtol(value_text, &end, 10);
        if (errno == 0 && end != value_text) {
            set_config_value(config, cursor, value);
        }
    }
    fclose(file);
}

static bool write_text(const char *path, const char *value) {
    int fd = open(path, O_WRONLY | O_CLOEXEC);
    if (fd < 0) {
        return false;
    }
    size_t length = strlen(value);
    ssize_t written = write(fd, value, length);
    int saved_errno = errno;
    close(fd);
    errno = saved_errno;
    return written == (ssize_t)length;
}

static bool write_number(const char *path, int value) {
    char text[32];
    int length = snprintf(text, sizeof(text), "%d\n", value);
    if (length < 0 || (size_t)length >= sizeof(text)) {
        errno = EOVERFLOW;
        return false;
    }
    return write_text(path, text);
}

static int64_t monotonic_milliseconds(void) {
    struct timespec timestamp;
    if (clock_gettime(CLOCK_MONOTONIC, &timestamp) != 0) {
        return -1;
    }
    return (int64_t)timestamp.tv_sec * 1000 +
           (int64_t)timestamp.tv_nsec / 1000000;
}

static bool haptic_pair_available(const char *duration, const char *activate) {
    return access(duration, W_OK) == 0 && access(activate, W_OK) == 0;
}

static void configure_haptics(struct bridge *bridge) {
    bridge->haptics_available = false;
    bridge->last_haptic_ms = 0;
    if (!bridge->config.haptics_enabled) return;
    char fingerprint[PROP_VALUE_MAX] = {0};
    __system_property_get("ro.build.fingerprint", fingerprint);
    bridge->custom_haptics = strncmp(fingerprint, "REDMAGIC/NX809J", 15) != 0;
    bridge->haptics_available =
        haptic_pair_available(HAPTIC_DURATION, HAPTIC_ACTIVATE) ||
        haptic_pair_available(HAPTIC_DURATION_AW, HAPTIC_ACTIVATE_AW);
    log_message(bridge->haptics_available ? "INFO" : "WARN",
        bridge->haptics_available ?
        (bridge->custom_haptics ? "haptics: custom ROM, AW preferred, driver gain retained"
                                : "haptics: stock ROM, legacy preferred") :
        "trigger haptics unavailable; continuing without feedback");
}

static void stop_haptic(struct bridge *bridge) {
    if (!bridge->pending_haptic_stop) return;
    if (!write_text(bridge->pending_haptic_stop, "0\n"))
        log_message("WARN", "trigger haptic stop write failed");
    bridge->pending_haptic_stop = NULL;
}

static void pulse_haptic(struct bridge *bridge) {
    if (!bridge->active || !bridge->config.haptics_enabled ||
        !bridge->haptics_available) return;

    int64_t now = monotonic_milliseconds();
    if (now < 0 || bridge->pending_haptic_stop ||
        (bridge->last_haptic_ms > 0 &&
         now - bridge->last_haptic_ms < MINIMUM_HAPTIC_GAP_MS)) return;

    const char *durations[] = { HAPTIC_DURATION, HAPTIC_DURATION_AW };
    const char *activations[] = { HAPTIC_ACTIVATE, HAPTIC_ACTIVATE_AW };
    // Custom-ROM tests confirmed pulses without modifying gain.
    for (int attempt = 0; attempt < 2; ++attempt) {
        int index = bridge->custom_haptics ? 1 - attempt : attempt;
        if (!haptic_pair_available(durations[index], activations[index]) ||
            !write_number(durations[index], bridge->config.haptic_duration_ms)) continue;
        if (!bridge->custom_haptics && index == 0 &&
            !write_number(HAPTIC_GAIN, bridge->config.haptic_gain)) continue;
        // Once activation is attempted, never replay on another backend.
        bridge->last_haptic_ms = now;
        if (!write_text(activations[index], "1\n")) {
            log_message("WARN", "trigger haptic activation failed");
            return;
        }
        if (bridge->custom_haptics) {
            int64_t started = monotonic_milliseconds();
            bridge->pending_haptic_stop = activations[index];
            bridge->haptic_stop_at_ms = (started < 0 ? now : started) +
                bridge->config.haptic_duration_ms;
        }
        return;
    }
    bridge->last_haptic_ms = now;
    log_message("WARN", "trigger haptic preparation failed; next press may retry");
}

static int haptic_poll_timeout(struct bridge *bridge) {
    if (!bridge->pending_haptic_stop) return 250;
    int64_t now = monotonic_milliseconds();
    if (now < 0 || now >= bridge->haptic_stop_at_ms) {
        stop_haptic(bridge);
        return 250;
    }
    int64_t remaining = bridge->haptic_stop_at_ms - now;
    return remaining < 250 ? (int)remaining : 250;
}

static bool read_mode(const char *path, int *mode) {
    char value[128];
    if (!read_line(path, value, sizeof(value))) {
        return false;
    }

    int parsed = -1;
    if (sscanf(value, "mode : %d", &parsed) != 1 ||
        (parsed != 0 && parsed != 1)) {
        return false;
    }
    *mode = parsed;
    return true;
}

static int configure_uinput(struct bridge *bridge) {
    struct input_absinfo x_info;
    struct input_absinfo y_info;
    struct input_absinfo slot_info;
    if (ioctl(bridge->touch_fd, EVIOCGABS(ABS_MT_POSITION_X), &x_info) < 0 ||
        ioctl(bridge->touch_fd, EVIOCGABS(ABS_MT_POSITION_Y), &y_info) < 0 ||
        ioctl(bridge->touch_fd, EVIOCGABS(ABS_MT_SLOT), &slot_info) < 0) {
        return -1;
    }

    int physical_slot_count = slot_info.maximum - slot_info.minimum + 1;
    if (slot_info.minimum != 0 || physical_slot_count <= 0 ||
        physical_slot_count > MAX_PHYSICAL_SLOTS) {
        errno = ERANGE;
        return -1;
    }

    bridge->x_max = x_info.maximum;
    bridge->y_max = y_info.maximum;
    bridge->physical_slot_count = physical_slot_count;

    int fd = open("/dev/uinput", O_WRONLY | O_NONBLOCK | O_CLOEXEC);
    if (fd < 0) {
        return -1;
    }

    int event_types[] = {EV_SYN, EV_KEY, EV_ABS};
    for (size_t index = 0; index < sizeof(event_types) / sizeof(event_types[0]); ++index) {
        if (ioctl(fd, UI_SET_EVBIT, event_types[index]) < 0) {
            close(fd);
            return -1;
        }
    }

    if (ioctl(fd, UI_SET_KEYBIT, BTN_TOUCH) < 0 ||
        ioctl(fd, UI_SET_KEYBIT, BTN_TOOL_FINGER) < 0 ||
        ioctl(fd, UI_SET_KEYBIT, KEY_WAKEUP) < 0 ||
        ioctl(fd, UI_SET_PROPBIT, INPUT_PROP_DIRECT) < 0) {
        close(fd);
        return -1;
    }

    int axes[] = {ABS_X, ABS_Y, ABS_MT_SLOT, ABS_MT_TRACKING_ID,
                  ABS_MT_TOUCH_MAJOR, ABS_MT_TOUCH_MINOR,
                  ABS_MT_POSITION_X, ABS_MT_POSITION_Y};
    for (size_t index = 0; index < sizeof(axes) / sizeof(axes[0]); ++index) {
        if (ioctl(fd, UI_SET_ABSBIT, axes[index]) < 0) {
            close(fd);
            return -1;
        }
    }

    struct uinput_user_dev device;
    memset(&device, 0, sizeof(device));
    snprintf(device.name, UINPUT_MAX_NAME_SIZE, "redmagic_trigger_bridge");
    device.id.bustype = BUS_VIRTUAL;
    device.id.vendor = 0x19d2;
    device.id.product = 0x8091;
    device.id.version = 1;
    int mirrored_axes[] = {ABS_X, ABS_Y, ABS_MT_TOUCH_MAJOR,
                           ABS_MT_TOUCH_MINOR, ABS_MT_POSITION_X,
                           ABS_MT_POSITION_Y};
    for (size_t index = 0;
         index < sizeof(mirrored_axes) / sizeof(mirrored_axes[0]); ++index) {
        int code = mirrored_axes[index];
        struct input_absinfo info;
        if (ioctl(bridge->touch_fd, EVIOCGABS(code), &info) == 0) {
            device.absmin[code] = info.minimum;
            device.absmax[code] = info.maximum;
            device.absfuzz[code] = info.fuzz;
            device.absflat[code] = info.flat;
        }
    }
    device.absmin[ABS_MT_SLOT] = 0;
    device.absmax[ABS_MT_SLOT] = physical_slot_count +
                                 TRIGGER_SLOT_COUNT - 1;
    device.absmin[ABS_MT_TRACKING_ID] = 0;
    device.absmax[ABS_MT_TRACKING_ID] = 65535;

    if (write(fd, &device, sizeof(device)) != (ssize_t)sizeof(device) ||
        ioctl(fd, UI_DEV_CREATE) < 0) {
        close(fd);
        return -1;
    }

    bridge->uinput_fd = fd;
    usleep(250000);
    return 0;
}

static void destroy_uinput(struct bridge *bridge) {
    if (bridge->uinput_fd < 0) {
        return;
    }
    ioctl(bridge->uinput_fd, UI_DEV_DESTROY);
    close(bridge->uinput_fd);
    bridge->uinput_fd = -1;
}

static bool emit_event(int fd, uint16_t type, uint16_t code, int32_t value) {
    struct input_event event;
    memset(&event, 0, sizeof(event));
    event.type = type;
    event.code = code;
    event.value = value;
    bool ok = write(fd, &event, sizeof(event)) == (ssize_t)sizeof(event);
    if (!ok) virtual_write_failed = true;
    return ok;
}

static void select_virtual_slot(struct bridge *bridge, int slot) {
    if (bridge->virtual_slot == slot) {
        return;
    }
    emit_event(bridge->uinput_fd, EV_ABS, ABS_MT_SLOT, slot);
    bridge->virtual_slot = slot;
}

static void reset_touch_state(struct bridge *bridge) {
    memset(bridge->physical_down, 0, sizeof(bridge->physical_down));
    memset(bridge->physical_x, 0, sizeof(bridge->physical_x));
    memset(bridge->physical_y, 0, sizeof(bridge->physical_y));
    memset(bridge->physical_x_valid, 0,
           sizeof(bridge->physical_x_valid));
    memset(bridge->physical_y_valid, 0,
           sizeof(bridge->physical_y_valid));
    for (int slot = 0; slot < MAX_PHYSICAL_SLOTS; ++slot) {
        bridge->physical_tracking_id[slot] = -1;
    }
    bridge->physical_slot = 0;
    bridge->virtual_slot = -1;
    bridge->physical_touch_down = false;
    bridge->combined_touch_down = false;
    bridge->down[SLOT_LEFT] = false;
    bridge->down[SLOT_RIGHT] = false;
}

static void drain_input(int fd) {
    struct input_event events[32];
    while (read(fd, events, sizeof(events)) > 0) {
    }
}

static bool any_trigger_down(const struct bridge *bridge) {
    return bridge->down[SLOT_LEFT] || bridge->down[SLOT_RIGHT];
}

static bool any_physical_down(const struct bridge *bridge) {
    for (int slot = 0; slot < bridge->physical_slot_count; ++slot) {
        if (bridge->physical_down[slot]) {
            return true;
        }
    }
    return false;
}

static int first_physical_down(const struct bridge *bridge) {
    for (int slot = 0; slot < bridge->physical_slot_count; ++slot) {
        if (bridge->physical_down[slot] &&
            bridge->physical_x_valid[slot] &&
            bridge->physical_y_valid[slot]) {
            return slot;
        }
    }
    return -1;
}

static void emit_combined_touch_state(struct bridge *bridge) {
    bool wanted = bridge->physical_touch_down || any_physical_down(bridge) ||
                  any_trigger_down(bridge);
    if (bridge->combined_touch_down == wanted) {
        return;
    }
    emit_event(bridge->uinput_fd, EV_KEY, BTN_TOOL_FINGER, wanted ? 1 : 0);
    emit_event(bridge->uinput_fd, EV_KEY, BTN_TOUCH, wanted ? 1 : 0);
    bridge->combined_touch_down = wanted;
}

static int current_rotation(void) {
    char value[PROP_VALUE_MAX] = {0};
    if (__system_property_get("sys.rm.trig_rot", value) <= 0) {
        return 0;
    }
    int rotation = atoi(value);
    return rotation >= 0 && rotation <= 3 ? rotation : 0;
}

static struct point raw_point(const struct bridge *bridge, int slot) {
    int rotation = current_rotation();
    struct point normalized = bridge->config.targets[rotation][slot];
    struct point result;

    switch (rotation) {
        case 1:
            result.x = (NORMALIZED_MAX - normalized.y) * bridge->x_max /
                       NORMALIZED_MAX;
            result.y = normalized.x * bridge->y_max / NORMALIZED_MAX;
            break;
        case 2:
            result.x = (NORMALIZED_MAX - normalized.x) * bridge->x_max /
                       NORMALIZED_MAX;
            result.y = (NORMALIZED_MAX - normalized.y) * bridge->y_max /
                       NORMALIZED_MAX;
            break;
        case 3:
            result.x = normalized.y * bridge->x_max / NORMALIZED_MAX;
            result.y = (NORMALIZED_MAX - normalized.x) * bridge->y_max /
                       NORMALIZED_MAX;
            break;
        default:
            result.x = normalized.x * bridge->x_max / NORMALIZED_MAX;
            result.y = normalized.y * bridge->y_max / NORMALIZED_MAX;
            break;
    }
    return result;
}

static void emit_primary_position(struct bridge *bridge) {
    int physical_slot = first_physical_down(bridge);
    if (physical_slot >= 0) {
        emit_event(bridge->uinput_fd, EV_ABS, ABS_X,
                   bridge->physical_x[physical_slot]);
        emit_event(bridge->uinput_fd, EV_ABS, ABS_Y,
                   bridge->physical_y[physical_slot]);
        return;
    }

    /*
     * A new physical contact reports its tracking ID before its coordinates.
     * Do not let a simultaneous trigger temporarily become the legacy primary
     * pointer or reuse coordinates left behind by the previous contact.
     */
    if (any_physical_down(bridge)) {
        return;
    }

    int slot = bridge->down[SLOT_LEFT] ? SLOT_LEFT :
               bridge->down[SLOT_RIGHT] ? SLOT_RIGHT : -1;
    if (slot < 0) {
        return;
    }

    struct point point = raw_point(bridge, slot);
    emit_event(bridge->uinput_fd, EV_ABS, ABS_X, point.x);
    emit_event(bridge->uinput_fd, EV_ABS, ABS_Y, point.y);
}

static void send_contact(struct bridge *bridge, int slot, bool pressed) {
    if (bridge->uinput_fd < 0) {
        return;
    }
    if (bridge->down[slot] == pressed) {
        return;
    }

    int virtual_slot = bridge->physical_slot_count + slot;
    select_virtual_slot(bridge, virtual_slot);
    if (pressed) {
        struct point point = raw_point(bridge, slot);
        int tracking_id = 65535 - slot;
        bridge->tracking_id[slot] = tracking_id;
        emit_event(bridge->uinput_fd, EV_ABS, ABS_MT_TRACKING_ID, tracking_id);
        emit_event(bridge->uinput_fd, EV_ABS, ABS_MT_POSITION_X, point.x);
        emit_event(bridge->uinput_fd, EV_ABS, ABS_MT_POSITION_Y, point.y);
        emit_event(bridge->uinput_fd, EV_ABS, ABS_MT_TOUCH_MAJOR, 32);
    } else {
        emit_event(bridge->uinput_fd, EV_ABS, ABS_MT_TRACKING_ID, -1);
    }
    bridge->down[slot] = pressed;
    emit_primary_position(bridge);
    emit_combined_touch_state(bridge);
    emit_event(bridge->uinput_fd, EV_SYN, SYN_REPORT, 0);

    /*
     * Complete the virtual touch frame before accessing the vibrator. Some
     * NX809J vibrator implementations can delay a sysfs write; issuing the
     * pulse first can collapse a short physical trigger press into an
     * effectively zero-length virtual contact once the queued release is read.
     */
    if (pressed) {
        pulse_haptic(bridge);
    }
}

static void release_contacts(struct bridge *bridge) {
    send_contact(bridge, SLOT_LEFT, false);
    send_contact(bridge, SLOT_RIGHT, false);
}

static void release_physical_contacts(struct bridge *bridge) {
    if (bridge->uinput_fd < 0) {
        return;
    }
    for (int slot = 0; slot < bridge->physical_slot_count; ++slot) {
        if (!bridge->physical_down[slot]) {
            continue;
        }
        select_virtual_slot(bridge, slot);
        emit_event(bridge->uinput_fd, EV_ABS, ABS_MT_TRACKING_ID, -1);
        bridge->physical_down[slot] = false;
        bridge->physical_tracking_id[slot] = -1;
        bridge->physical_x_valid[slot] = false;
        bridge->physical_y_valid[slot] = false;
    }
    bridge->physical_touch_down = false;
    emit_combined_touch_state(bridge);
    emit_event(bridge->uinput_fd, EV_SYN, SYN_REPORT, 0);
}

static void process_touch_input(struct bridge *bridge) {
    struct input_event events[32];
    ssize_t bytes = read(bridge->touch_fd, events, sizeof(events));
    if (bytes <= 0 || !bridge->active || bridge->uinput_fd < 0) {
        return;
    }

    size_t count = (size_t)bytes / sizeof(events[0]);
    for (size_t index = 0; index < count; ++index) {
        struct input_event event = events[index];

        if (event.type == EV_ABS && event.code == ABS_MT_SLOT) {
            if (event.value < 0 || event.value >= bridge->physical_slot_count) {
                continue;
            }
            bridge->physical_slot = event.value;
            select_virtual_slot(bridge, event.value);
            continue;
        }

        if (event.type == EV_ABS &&
            (event.code == ABS_MT_TRACKING_ID ||
             event.code == ABS_MT_POSITION_X ||
             event.code == ABS_MT_POSITION_Y ||
             event.code == ABS_MT_TOUCH_MAJOR ||
             event.code == ABS_MT_TOUCH_MINOR)) {
            select_virtual_slot(bridge, bridge->physical_slot);
        }

        if (event.type == EV_ABS && event.code == ABS_MT_TRACKING_ID) {
            int slot = bridge->physical_slot;
            if (slot >= 0 && slot < bridge->physical_slot_count) {
                bridge->physical_down[slot] = event.value >= 0;
                bridge->physical_tracking_id[slot] = event.value;
                bridge->physical_x_valid[slot] = false;
                bridge->physical_y_valid[slot] = false;
            }
            emit_event(bridge->uinput_fd, event.type, event.code, event.value);
            continue;
        }

        if (event.type == EV_ABS &&
            (event.code == ABS_MT_POSITION_X ||
             event.code == ABS_MT_POSITION_Y)) {
            int slot = bridge->physical_slot;
            if (slot >= 0 && slot < bridge->physical_slot_count) {
                if (event.code == ABS_MT_POSITION_X) {
                    bridge->physical_x[slot] = event.value;
                    bridge->physical_x_valid[slot] = true;
                } else {
                    bridge->physical_y[slot] = event.value;
                    bridge->physical_y_valid[slot] = true;
                }
            }
            emit_event(bridge->uinput_fd, event.type, event.code, event.value);
            continue;
        }

        if (event.type == EV_KEY &&
            (event.code == BTN_TOUCH || event.code == BTN_TOOL_FINGER)) {
            if (event.code == BTN_TOUCH) {
                bridge->physical_touch_down = event.value != 0;
            }
            continue;
        }

        if (event.type == EV_SYN && event.code == SYN_REPORT) {
            emit_primary_position(bridge);
            emit_combined_touch_state(bridge);
            emit_event(bridge->uinput_fd, EV_SYN, SYN_REPORT, 0);
            continue;
        }

        emit_event(bridge->uinput_fd, event.type, event.code, event.value);
    }
}

static void deactivate_bridge(struct bridge *bridge) {
    unlink(READY_PATH);
    stop_haptic(bridge);
    release_contacts(bridge);
    release_physical_contacts(bridge);

    if (bridge->touch_grabbed) {
        ioctl(bridge->touch_fd, EVIOCGRAB, 0);
        bridge->touch_grabbed = false;
    }
    if (bridge->sar1_grabbed) {
        ioctl(bridge->sar1_fd, EVIOCGRAB, 0);
        bridge->sar1_grabbed = false;
    }
    if (bridge->sar0_grabbed) {
        ioctl(bridge->sar0_fd, EVIOCGRAB, 0);
        bridge->sar0_grabbed = false;
    }

    destroy_uinput(bridge);
    reset_touch_state(bridge);
    bridge->haptics_available = false;
    bridge->last_haptic_ms = 0;

    const char *mode_paths[2] = {SAR0_MODE, SAR1_MODE};
    for (int index = 0; index < 2; ++index) {
        if (!bridge->original_mode_valid[index]) {
            continue;
        }
        const char *value = bridge->original_mode[index] == 0 ? "0\n" : "1\n";
        if (!write_text(mode_paths[index], value)) {
            log_message("WARN", "unable to restore trigger hardware mode");
        }
        bridge->original_mode_valid[index] = false;
    }

    if (bridge->active) {
        log_message("INFO", "trigger bridge deactivated");
    }
    bridge->active = false;
}

static bool activate_bridge(struct bridge *bridge) {
    if (bridge->active) {
        return true;
    }

    if (!bridge->config.grab_devices) {
        log_message("ERROR", "merged touch proxy requires grab_devices=1");
        return false;
    }

    bridge->original_mode_valid[0] = read_mode(SAR0_MODE,
                                                &bridge->original_mode[0]);
    bridge->original_mode_valid[1] = read_mode(SAR1_MODE,
                                                &bridge->original_mode[1]);

    if (!write_text(SAR0_MODE, "1\n") || !write_text(SAR1_MODE, "1\n")) {
        log_message("ERROR", "unable to arm shoulder-trigger hardware");
        deactivate_bridge(bridge);
        return false;
    }

    drain_input(bridge->touch_fd);
    drain_input(bridge->sar0_fd);
    drain_input(bridge->sar1_fd);
    reset_touch_state(bridge);

    if (configure_uinput(bridge) < 0) {
        log_message("ERROR", "unable to create merged virtual touchscreen");
        deactivate_bridge(bridge);
        return false;
    }

    if (ioctl(bridge->sar0_fd, EVIOCGRAB, 1) < 0) {
        char error[128];
        snprintf(error, sizeof(error), "unable to grab SAR0 trigger device: %s", strerror(errno));
        log_message("ERROR", error);
        deactivate_bridge(bridge);
        return false;
    }
    bridge->sar0_grabbed = true;
    if (ioctl(bridge->sar1_fd, EVIOCGRAB, 1) < 0) {
        char error[128];
        snprintf(error, sizeof(error), "unable to grab SAR1 trigger device: %s", strerror(errno));
        log_message("ERROR", error);
        deactivate_bridge(bridge);
        return false;
    }
    bridge->sar1_grabbed = true;
    if (ioctl(bridge->touch_fd, EVIOCGRAB, 1) < 0) {
        log_message("ERROR", "unable to grab physical touchscreen");
        deactivate_bridge(bridge);
        return false;
    }
    bridge->touch_grabbed = true;

    bridge->active = true;
    virtual_write_failed = false;
    configure_haptics(bridge);
    // Publish only after all exclusive grabs and virtual-device creation succeeded.
    int ready_fd = open(READY_PATH, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0600);
    bool ready = false;
    if (ready_fd >= 0) {
        char pid[32];
        int length = snprintf(pid, sizeof(pid), "%ld\n", (long)getpid());
        ready = length > 0 && (size_t)length < sizeof(pid) &&
                write(ready_fd, pid, (size_t)length) == length;
        close(ready_fd);
    }
    if (!ready) {
        log_message("ERROR", "unable to publish bridge readiness");
        deactivate_bridge(bridge);
        return false;
    }
    log_message("INFO", "trigger bridge activated with merged touch proxy");
    return true;
}

static void process_input(struct bridge *bridge, int fd, int expected_code,
                          int configured_slot) {
    struct input_event events[16];
    ssize_t bytes = read(fd, events, sizeof(events));
    if (bytes <= 0) {
        return;
    }

    size_t count = (size_t)bytes / sizeof(events[0]);
    int slot = bridge->config.swap_triggers ? 1 - configured_slot : configured_slot;
    for (size_t index = 0; index < count; ++index) {
        if (bridge->active && events[index].type == EV_KEY &&
            events[index].code == expected_code) {
            send_contact(bridge, slot, events[index].value != 0);
        }
    }
}

static void close_bridge(struct bridge *bridge) {
    deactivate_bridge(bridge);
    destroy_uinput(bridge);
    if (bridge->sar0_fd >= 0) close(bridge->sar0_fd);
    if (bridge->sar1_fd >= 0) close(bridge->sar1_fd);
    if (bridge->touch_fd >= 0) close(bridge->touch_fd);
}

int main(void) {
    struct bridge bridge;
    memset(&bridge, 0, sizeof(bridge));
    bridge.sar0_fd = -1;
    bridge.sar1_fd = -1;
    bridge.touch_fd = -1;
    bridge.uinput_fd = -1;
    reset_touch_state(&bridge);

    if (!is_supported_device()) {
        log_message("ERROR", "unsupported device; expected NX809J");
        return EXIT_FAILURE;
    }

    unlink(READY_PATH);
    load_config(&bridge.config);
    if (!bridge.config.enabled) {
        log_message("INFO", "bridge disabled by configuration");
        return EXIT_SUCCESS;
    }

    bridge.sar0_fd = find_input_device(SAR0_NAME);
    bridge.sar1_fd = find_input_device(SAR1_NAME);
    bridge.touch_fd = find_input_device(TOUCH_NAME);
    if (bridge.sar0_fd < 0 || bridge.sar1_fd < 0 || bridge.touch_fd < 0) {
        log_message("ERROR", "required input device was not found");
        close_bridge(&bridge);
        return EXIT_FAILURE;
    }

    signal(SIGINT, handle_stop_signal);
    signal(SIGTERM, handle_stop_signal);
    signal(SIGHUP, handle_reload_signal);
    signal(SIGUSR1, handle_reload_signal);
    log_message("INFO", "trigger bridge started inactive without virtual touch");

    struct pollfd poll_fds[3] = {
        {.fd = bridge.sar0_fd, .events = POLLIN},
        {.fd = bridge.sar1_fd, .events = POLLIN},
        {.fd = bridge.touch_fd, .events = POLLIN},
    };
    time_t next_activation_attempt = 0;

    while (!stop_requested) {
        if (reload_requested) {
            reload_requested = 0;
            struct config updated;
            load_config(&updated);
            // Duplicate on/reload notifications must not destroy a live touchscreen.
            if (memcmp(&updated, &bridge.config, sizeof(updated)) != 0 ||
                access(ACTIVE_PATH, F_OK) != 0) {
                deactivate_bridge(&bridge);
            }
            bridge.config = updated;
            next_activation_attempt = 0;
        }

        bool should_be_active = bridge.config.enabled &&
                                access(ACTIVE_PATH, F_OK) == 0;
        time_t now = time(NULL);
        if (should_be_active && !bridge.active &&
            now >= next_activation_attempt) {
            if (!activate_bridge(&bridge)) {
                next_activation_attempt = now + 2;
            }
        } else if (!should_be_active && bridge.active) {
            deactivate_bridge(&bridge);
            next_activation_attempt = 0;
        }

        int result = poll(poll_fds, 3, haptic_poll_timeout(&bridge));
        if (result < 0) {
            if (errno == EINTR) {
                continue;
            }
            log_message("ERROR", "input polling failed");
            break;
        }
        if ((poll_fds[0].revents & (POLLERR | POLLHUP | POLLNVAL)) != 0 ||
            (poll_fds[1].revents & (POLLERR | POLLHUP | POLLNVAL)) != 0 ||
            (poll_fds[2].revents & (POLLERR | POLLHUP | POLLNVAL)) != 0) {
            log_message("ERROR", "required input device disconnected");
            break;
        }
        if ((poll_fds[0].revents & POLLIN) != 0) {
            process_input(&bridge, bridge.sar0_fd, KEY_F7, SLOT_LEFT);
        }
        if ((poll_fds[1].revents & POLLIN) != 0) {
            process_input(&bridge, bridge.sar1_fd, KEY_F8, SLOT_RIGHT);
        }
        if ((poll_fds[2].revents & POLLIN) != 0) {
            process_touch_input(&bridge);
        }
        if (bridge.active && virtual_write_failed) {
            log_message("ERROR", "virtual input write failed; releasing physical touchscreen");
            unlink(ACTIVE_PATH);
            deactivate_bridge(&bridge);
            virtual_write_failed = false;
        }
    }

    close_bridge(&bridge);
    log_message("INFO", "trigger bridge stopped cleanly");
    return EXIT_SUCCESS;
}
