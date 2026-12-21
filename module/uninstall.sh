#!/system/bin/sh

STATE_DIR="/data/adb/redmagic_trigger_bridge"
MODDIR="${0%/*}"
READY_FILE="$STATE_DIR/ready"
. "$MODDIR/mapper-owner.sh"
rom_compat=0
rom_mapper_supported && rom_compat=1
touch "$STATE_DIR/disabled" 2>/dev/null
rm -f "$STATE_DIR/active"

pid="$(cat "$STATE_DIR/bridge.pid" 2>/dev/null)"
case "$pid" in
    ""|*[!0-9]*) ;;
    *) kill "$pid" 2>/dev/null ;;
esac

if [ "$rom_compat" = 1 ]; then
    sh "$MODDIR/bridge-control.sh" off || exit 1
else
    printf '0\n' > /sys/class/leds/sar0/mode_operation 2>/dev/null
    printf '0\n' > /sys/class/leds/sar1/mode_operation 2>/dev/null
fi
rm -rf "$STATE_DIR"
