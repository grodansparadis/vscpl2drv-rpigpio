# Changes in vscpl2drv-rpigpio

Every change that goes into a release is listed here, newest release first.
Add each change under **Unreleased** when it is made. When a release is
tagged, rename **Unreleased** to the version and date, and start a new
**Unreleased** section above it.

## Unreleased

## v2026.12.7-alpha - 2026-12-23

Alpha: tested with simulated hardware only.

- Docs: install with apt from the VSCP apt repository, https://apt.vscp.org
- Fix: a log file that cannot be opened no longer stops the driver: it is reported, and the driver logs without it. The log file is only opened when file logging is enabled.
- Fix: debug and trace messages reach the log when its level asks for them (the logger itself held them back at info).

## v2026.12.5-alpha - 2026-12-16

Alpha: tested with simulated hardware only.

- Fix: VSCPRead failed at once with a timeout of four seconds or more (vscp_sem_wait refuses such waits); it now waits in parts.
- Fix: 32-bit builds (armhf) use 64-bit file offsets, so listing a folder with large inode numbers does not fail.

## v2026.12.3-alpha - 2026-12-16

First alpha of the rewritten driver: tested with simulated hardware only, not yet on a Raspberry Pi with real hardware.

- The driver is rewritten for Linux on the Raspberry Pi 1-5 (32-bit and 64-bit) and other Linux computers. It uses the kernel's GPIO character device (uAPI v2) and the PWM sysfs interface instead of pigpio, so it also works on the Pi 5.
- Inputs: bias, active low, debounce and edge events from the kernel (event driven, no polling), with the edge's time stamp; periodic state reports.
- Outputs: CLASS1.CONTROL TurnOn, TurnOff, Toggle state, Timed pulse on/off and Sync, by index, zone and subzone, or CLASS2.LEVEL1.CONTROL with the driver's GUID; push-pull, open drain or open source; initial and close state.
- PWM: duty cycle or servo position from CLASS1.CONTROL Change level, reported with Level Changed.
- Decision matrix: any event (also the driver's own input events) to on, off, toggle, pulse, status, level, frequency, pwm-on, pwm-off or report on named targets.
- Every event the driver sends can be configured (class, type, data with placeholders, GUID) or turned off.
- JSON configuration (the old XML configuration is gone), spdlog logging, a simulated GPIO chip.
- CMake build with the VSCP code, spdlog and nlohmann/json fetched by CMake (the vscp submodule is gone), Debian packages for amd64, arm64 and armhf, and a test with the simulated chip.
- docsify manual with a PDF, and a man page.
- The vscp submodule (vscp) points to the latest vscp master (d75d4f5c6)
- Adding subrepo (b558862)
- Transfered from main repository (cb68b26)
- Initial commit (5cedc48)

No release has been tagged yet.
