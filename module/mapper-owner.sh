#!/system/bin/sh
# NX809J Evolution ROM mapper interoperability. Never touch stock TGK.
# Contract audited in IronShing/android_device_nubia_NX809J nx809j-evo12:
# triggermap/trigger_map.c, trigger_map.rc, TriggerMapperActivity.java.
NATIVE_LEASE="$STATE_DIR/rom-mapper-properties"
NATIVE_STOPPED="$STATE_DIR/rom-mapper-stopped"

rom_mapper_supported() {
    [ "$(getprop ro.product.device)" = NX809J ] || return 1
    case "$(getprop ro.build.fingerprint | tr A-Z a-z)" in
        redmagic/nx809j*) return 1 ;;
    esac
    case "$(getprop ro.build.display.id | tr A-Z a-z)" in redmagicos*) return 1 ;; esac
    [ -x /system_ext/bin/trigger_map ] &&
        [ -n "$(getprop init.svc.trigger_map)" ] &&
        grep -Eq '^[[:space:]]*service[[:space:]]+trigger_map[[:space:]]+/system_ext/bin/trigger_map([[:space:]]|$)' /system_ext/etc/init/trigger_map.rc
}

wait_mapper_state() {
    count=0
    while [ "$count" -lt 15 ]; do
        [ "$(getprop init.svc.trigger_map)" = "$1" ] && return 0
        count=$((count + 1))
        sleep 0.2
    done
    return 1
}

# Restore only properties that still have our last written value, so changes
# made by RedMagic Control during the lease are not overwritten.
restore_native_properties() {
    [ -f "$NATIVE_LEASE" ] || return 0
    rom_mapper_supported || return 0
    failed=0
    while IFS='|' read -r key old new; do
        case "$key" in
            persist.sys.rm.trig_l_x|persist.sys.rm.trig_l_y|persist.sys.rm.trig_r_x|persist.sys.rm.trig_r_y|persist.sys.rm.trig_l_x_land|persist.sys.rm.trig_l_y_land|persist.sys.rm.trig_r_x_land|persist.sys.rm.trig_r_y_land|persist.sys.rm.trig_haptic) ;;
            *) failed=1; continue ;;
        esac
        if [ "$(getprop "$key")" = "$new" ]; then
            setprop "$key" "$old" && [ "$(getprop "$key")" = "$old" ] || failed=1
        fi
    done < "$NATIVE_LEASE"
    [ "$failed" = 0 ] || return 1
    rm -f "$NATIVE_LEASE"
}

restore_rom_mapper() {
    [ -f "$NATIVE_STOPPED" ] || return 0
    rom_mapper_supported || return 0
    # Respect a user turning off the ROM mapper during our session.
    prior_switch=$(cat "$NATIVE_STOPPED")
    current_switch=$(getprop persist.sys.rm.trig_map)
    if [ "$prior_switch" != "$current_switch" ]; then
        case "$current_switch" in 0|false) rm -f "$NATIVE_STOPPED"; return 0 ;; esac
    fi
    if [ "$(getprop init.svc.trigger_map)" != running ]; then
        setprop ctl.start trigger_map && wait_mapper_state running || return 1
    fi
    rm -f "$NATIVE_STOPPED"
}

release_rom_mapper() {
    rom_mapper_supported || return 0
    restore_native_properties || return 1
    case "$(getprop init.svc.trigger_map)" in
        stopped) return 0 ;;
        running)
            # Journal before the stop; off/uninstall/supervisor can recover.
            getprop persist.sys.rm.trig_map > "$NATIVE_STOPPED" || return 1
            chmod 0600 "$NATIVE_STOPPED"
            if setprop ctl.stop trigger_map && wait_mapper_state stopped; then
                echo "ROM trigger_map temporarily released" >&2
                return 0
            fi
            restore_rom_mapper
            return 1 ;;
        *) return 1 ;;
    esac
}

# Both upstream engines have the same device name. Verify merged slot
# capacity instead of treating a legacy separate touchscreen as ready.
slot_max() {
    getevent -lp "$1" 2>/dev/null |
        sed -n 's/.*ABS_MT_SLOT.*max \([0-9][0-9]*\).*/\1/p' | head -n 1
}

native_ready() {
    rom_mapper_supported || return 1
    [ "$(getprop init.svc.trigger_map)" = running ] || return 1
    [ "$(getprop sys.rm.game_front)" = 1 ] || return 1
    case "$(getprop persist.sys.rm.trig_map)" in 1|true) ;; *) return 1 ;; esac
    case "$(getprop persist.sys.rm.trig_merge)" in 0|false) return 1 ;; esac
    case "$(getprop persist.sys.rm.trigger_left)" in 0|false) return 1 ;; esac
    case "$(getprop persist.sys.rm.trigger_right)" in 0|false) return 1 ;; esac
    physical=""; virtual=""
    for n in /sys/class/input/event*/device/name; do
        case "$(cat "$n" 2>/dev/null)" in
            synaptics_tcm_touch) physical=${n%/device/name}; physical="/dev/input/${physical##*/}" ;;
            trigger_map) virtual=${n%/device/name}; virtual="/dev/input/${virtual##*/}" ;;
        esac
    done
    [ -n "$physical" ] && [ -n "$virtual" ] || return 1
    pmax=$(slot_max "$physical")
    vmax=$(slot_max "$virtual")
    case "$pmax:$vmax" in *[!0-9:]*|:|:*|*:) return 1 ;; esac
    [ "$vmax" -eq "$((pmax + 2))" ]
}

native_status() {
    [ -f "$NATIVE_LEASE" ] && native_ready || return 1
    while IFS='|' read -r key old new; do
        [ "$(getprop "$key")" = "$new" ] || return 1
    done < "$NATIVE_LEASE"
}

native_apply() {
    [ "$#" -eq 5 ] || return 1
    case "$1" in portrait) suffix="" ;; landscape) suffix="_land" ;; *) return 1 ;; esac
    shift
    for v in "$@"; do
        case "$v" in ""|*[!0-9]*) return 1 ;; esac
        [ "$v" -le 1000 ] || return 1
    done
    if [ -f "$NATIVE_LEASE" ] && ! native_status; then
        # A ROM controller changed the shared state: do not fight it.
        restore_native_properties
        return 1
    fi
    rom_mapper_supported || return 1
    [ "$(getprop init.svc.trigger_map)" = running ] || return 1
    tries=0
    while ! native_ready; do
        tries=$((tries + 1))
        [ "$tries" -lt 8 ] || return 1
        sleep 0.2
    done
    # Store an undo journal before changing any persistent property.
    restore_native_properties || return 1
    umask 077
    : > "$NATIVE_LEASE" || return 1
    for axis in l_x l_y r_x r_y; do
        key="persist.sys.rm.trig_${axis}${suffix}"
        old=$(getprop "$key")
        case "$old" in *'|'*) restore_native_properties; return 1 ;; esac
        printf '%s|%s|%s\n' "$key" "$old" "$1" >> "$NATIVE_LEASE" || return 1
        shift
    done
    key=persist.sys.rm.trig_haptic
    printf '%s|%s|0\n' "$key" "$(getprop "$key")" >> "$NATIVE_LEASE" || return 1
    while IFS='|' read -r key old new; do
        if [ "$old" != "$new" ]; then
            setprop "$key" "$new" || { restore_native_properties; return 1; }
        fi
    done < "$NATIVE_LEASE"
    native_status || { restore_native_properties; return 1; }
}

wait_bridge_released() {
    count=0
    while [ "$count" -lt 20 ]; do
        found=0
        for n in /sys/class/input/event*/device/name; do
            [ "$(cat "$n" 2>/dev/null)" = redmagic_trigger_bridge ] && found=1
        done
        if [ "$found" = 0 ]; then
            [ ! -e "$READY_FILE" ] && return 0
            owner=$(cat "$STATE_DIR/bridge.pid" 2>/dev/null)
            case "$owner" in ""|*[!0-9]*) return 0 ;; esac
            kill -0 "$owner" 2>/dev/null || return 0
        fi
        count=$((count + 1))
        sleep 0.2
    done
    return 1
}
