# Evolution X 12.5 NX809J test
Owner physically verified both haptic sysfs pairs at 100 ms with existing
gain and an explicit stop. Non-stock fingerprints now prefer AW, then legacy
before activation. Stock prefers legacy and retains configured gain. The
custom path schedules a stop in the input poll loop rather than sleeping there.
A failed preparation/activation is retried on a subsequent press, not by
replaying an uncertain activation. No input device or touch mapping changes.
Install with Toolbox 2.8.0 test, reboot and enable a mapped profile with
haptics. Verify both shoulders, fast taps and physical touchscreen; report
the bridge log and capability diagnostics if feedback remains absent.
