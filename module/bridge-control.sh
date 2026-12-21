#!/system/bin/sh

STATE_DIR="/data/adb/redmagic_trigger_bridge"
ACTIVE_FILE="$STATE_DIR/active"
PID_FILE="$STATE_DIR/bridge.pid"
READY_FILE="$STATE_DIR/ready"
MODDIR="${0%/*}"
. "$MODDIR/mapper-owner.sh"

notify_daemon() {
    pid="$(cat "$PID_FILE" 2>/dev/null)"
    case "$pid" in
        ""|*[!0-9]*) return 0 ;;
        *) kill -USR1 "$pid" 2>/dev/null || true ;;
    esac
}

mkdir -p "$STATE_DIR" || exit 1
chmod 0700 "$STATE_DIR"

case "${1:-status}" in
    on|enable|activate)
        release_rom_mapper || exit 1
        if [ ! -e "$ACTIVE_FILE" ]; then
            : > "$ACTIVE_FILE" || { restore_rom_mapper; exit 1; }
            chmod 0600 "$ACTIVE_FILE"
            notify_daemon
        fi
        printf 'active\n'
        ;;
    off|disable|deactivate)
        if [ -e "$ACTIVE_FILE" ]; then
            rm -f "$ACTIVE_FILE"
            notify_daemon
        fi
        restore_native_properties || exit 1
        if [ -f "$NATIVE_STOPPED" ] && rom_mapper_supported; then
            wait_bridge_released && restore_rom_mapper || exit 1
        fi
        printf 'inactive\n'
        ;;
    native-on)
        # App calls this only for compatible hold-only, haptics-off profiles.
        [ ! -e "$ACTIVE_FILE" ] && [ ! -e "$NATIVE_STOPPED" ] || exit 1
        shift
        native_apply "$@" || exit 1
        printf 'native-active\n'
        ;;
    native-status)
        if native_status; then printf 'native-active\n'; else printf 'inactive\n'; fi
        ;;
    reload)
        notify_daemon
        printf 'reloaded\n'
        ;;
    status)
        pid="$(cat "$PID_FILE" 2>/dev/null)"
        ready="$(cat "$READY_FILE" 2>/dev/null)"
        if [ ! -e "$ACTIVE_FILE" ]; then
            printf 'inactive\n'
        elif [ -n "$pid" ] && [ "$ready" = "$pid" ] && kill -0 "$pid" 2>/dev/null; then
            printf 'active\n'
        else
            printf 'starting\n'
        fi
        ;;
    *)
        printf 'Usage: %s {on|off|reload|status|native-on|native-status}\n' "$0" >&2
        exit 2
        ;;
esac
