#!/bin/sh
set -eu
STATE_DIR=$(mktemp -d)
trap 'rm -rf "$STATE_DIR"' EXIT
READY_FILE="$STATE_DIR/ready"
mkdir "$STATE_DIR/props"
. "$(dirname "$0")/../module/mapper-owner.sh"
getprop() { cat "$STATE_DIR/props/$1" 2>/dev/null || true; }
setprop() {
    case "$1" in
        ctl.stop) [ "$2" = trigger_map ] || return 1; printf stopped > "$STATE_DIR/props/init.svc.trigger_map" ;;
        ctl.start) [ "$2" = trigger_map ] || return 1; printf running > "$STATE_DIR/props/init.svc.trigger_map" ;;
        *) printf '%s' "$2" > "$STATE_DIR/props/$1" ;;
    esac
}
setprop ro.product.device NX809J
setprop ro.build.fingerprint REDMAGIC/NX809J/test
setprop init.svc.trigger_map running
if rom_mapper_supported; then exit 1; fi
release_rom_mapper
[ "$(getprop init.svc.trigger_map)" = running ]
# Emulate the already verified ROM identity and active merged touchscreen.
rom_mapper_supported() { return 0; }
native_ready() { [ "$(getprop init.svc.trigger_map)" = running ]; }
setprop persist.sys.rm.trig_map 1
setprop persist.sys.rm.trig_l_x_land 20
setprop persist.sys.rm.trig_haptic 25
native_apply landscape 700 200 300 800
native_status
[ "$(getprop persist.sys.rm.trig_l_x_land)" = 700 ]
[ "$(getprop persist.sys.rm.trig_haptic)" = 0 ]
# A competing ROM controller changes a coordinate: do not overwrite it.
setprop persist.sys.rm.trig_l_x_land 600
if native_status; then exit 1; fi
if native_apply landscape 700 200 300 800; then exit 1; fi
[ "$(getprop persist.sys.rm.trig_l_x_land)" = 600 ]
[ "$(getprop persist.sys.rm.trig_haptic)" = 25 ]
[ ! -f "$NATIVE_LEASE" ]
release_rom_mapper
[ "$(getprop init.svc.trigger_map)" = stopped ]
[ -f "$NATIVE_STOPPED" ]
release_rom_mapper
restore_rom_mapper
[ "$(getprop init.svc.trigger_map)" = running ]
[ ! -f "$NATIVE_STOPPED" ]
# Service already stopped: do not start it on cleanup.
setprop init.svc.trigger_map stopped
release_rom_mapper
restore_rom_mapper
[ "$(getprop init.svc.trigger_map)" = stopped ]
# User explicitly disabled mapping during our session.
setprop init.svc.trigger_map running
release_rom_mapper
setprop persist.sys.rm.trig_map 0
restore_rom_mapper
[ "$(getprop init.svc.trigger_map)" = stopped ]
[ ! -f "$NATIVE_STOPPED" ]
echo "mapper ownership tests passed"
