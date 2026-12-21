# Evolution X: shared trigger mapper ownership (test)

On NX809J, IronShing's nx809j-evo12 tree includes a system_ext `trigger_map`
service. Its merged engine is credited upstream as a port of Redmagic Trigger
Bridge. Source contract:
[trigger_map.c](https://github.com/IronShing/android_device_nubia_NX809J/blob/nx809j-evo12/triggermap/trigger_map.c),
[trigger_map.rc](https://github.com/IronShing/android_device_nubia_NX809J/blob/nx809j-evo12/triggermap/trigger_map.rc)
and the RedMagicControl position picker.

The Toolbox can request `bridge-control.sh native-on portrait|landscape lx ly rx ry`
with canonical panel per-mille coordinates when both sides are hold mappings,
haptics and bridge feedback are off, and the ROM has its merged touchscreen
active. A two-extra-slot check rejects the ROM's standalone legacy mode.
The ROM owns its game foreground flag, rotation and enable settings; Toolbox
does not modify those. Position and haptic property changes are journaled and
restored when unchanged by the other controller. `native-status` verifies the
merged device and property values. This is a test adapter, not a tested physical
native mapping on Evo X yet.

For fallback, the controller detects the exact service declaration and binary
on non-stock NX809J, temporarily stops only that service, and records ownership
before requesting its own bridge. Off waits for release of the virtual device
before restoring a previously running ROM service. The supervisor recovers
interrupted bridge sessions; boot and uninstall attempt cleanup. The ROM's
persistent map enable is not altered, and no services are stopped on stock.
The 0.3.6 direct haptic implementation is unchanged.

Host simulation: `sh tests/mapper-owner-test.sh`. Physical validation required
on both ROM families. A native property conflict fails closed to the bridge.
