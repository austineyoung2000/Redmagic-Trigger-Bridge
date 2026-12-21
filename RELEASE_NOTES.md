# Redmagic Trigger Bridge 0.3.7

Evolution X 12.5 (Android 17) and custom-ROM compatibility update for the REDMAGIC 11 Pro (NX809J). Existing stock REDMAGIC OS behavior remains the preferred native-TGK path in Toolbox.

## Changes

- Use the confirmed AW vibrator sysfs pair on custom ROMs, with legacy fallback before activation; retain stock legacy gain and vibration handling.
- Schedule custom-ROM haptic stop in the daemon's input poll loop, avoiding sleeps that can interrupt merged touch processing.
- Support ownership-aware handoff with the NX809J ROM trigger_map service. Prefer the verified merged ROM mapper for compatible hold-only profiles; fall back to the module as requested by Toolbox.
- Confirm live merged-device state, journal modified ROM properties, and restore the previous service/property ownership on disable, recovery and uninstall.
- Stop only the identified non-stock ROM mapper when necessary for bridge input ownership; leave stock services untouched. Fail closed when a compatible native mapping cannot be confirmed.
- Retain the existing merged touchscreen, notification/boot recovery, and optional haptic paths.

## Installation

Flash `Redmagic-Trigger-Bridge-v0.3.7.zip` through KernelSU, Magisk or APatch, verify the SHA-256 sidecar and reboot. Use [Redmagic 11 Toolbox 2.8.6](https://github.com/austineyoung2000/Redmagic-11-Toolbox/releases/tag/v2.8.6) for the ownership-aware mapping selection. No forced global activation is required.

## Validation and limitations

The compatibility-branch CI build passed. The owner verified the custom ROM's physical haptic pair and manually activated bridge feedback; exhaustive physical regression testing of the final module + app pairing on stock and custom ROMs is still pending. Native ROM hold mappings are intentionally a limited adapter, and full proprietary TGK functionality is not emulated.

Credit: IronShing's NX809J `trigger_map` service/property contract, itself credited upstream as a port of Redmagic Trigger Bridge.
