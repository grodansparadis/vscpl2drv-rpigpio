# vscpl2drv-rpigpio

![License](https://img.shields.io/badge/license-MIT-blue.svg)
[![Linux](https://github.com/grodansparadis/vscpl2drv-rpigpio/actions/workflows/build-linux.yml/badge.svg?branch=master)](https://github.com/grodansparadis/vscpl2drv-rpigpio/actions/workflows/build-linux.yml?query=branch%3Amaster+is%3Asuccess)
[![Raspberry Pi arm64](https://github.com/grodansparadis/vscpl2drv-rpigpio/actions/workflows/build-raspberry-pi-arm64.yml/badge.svg?branch=master)](https://github.com/grodansparadis/vscpl2drv-rpigpio/actions/workflows/build-raspberry-pi-arm64.yml?query=branch%3Amaster+is%3Asuccess)
[![Raspberry Pi armhf](https://github.com/grodansparadis/vscpl2drv-rpigpio/actions/workflows/build-raspberry-pi-armhf.yml/badge.svg?branch=master)](https://github.com/grodansparadis/vscpl2drv-rpigpio/actions/workflows/build-raspberry-pi-armhf.yml?query=branch%3Amaster+is%3Asuccess)
[![Project Status: Active](https://www.repostatus.org/badges/latest/active.svg)](https://www.repostatus.org/#active)

<img src="./logo.png" width="100">

  * **Available for**: Linux (Raspberry Pi 1-5, 32-bit and 64-bit, and other Linux computers)
  * **Driver**: libvscpl2drv-rpigpio.so

## Introduction

A VSCP Level II driver for the GPIO pins of a Raspberry Pi or any other Linux computer.

* **Inputs** send events on their edges (from the kernel, with pull-up/down and debounce; nothing is polled) and can report their state at an interval.
* **Outputs** are set by CLASS1.CONTROL TurnOn, TurnOff, Toggle state and timed pulses, and report each change.
* **PWM** channels (duty cycle or servo position) are set by CLASS1.CONTROL Change level.
* A **decision matrix** ties any event, also the driver's own input events, to an action on named outputs, inputs or PWM channels.
* Every event the driver sends can be configured: class, type, data and GUID.
* **No libraries**: the kernel's GPIO character device and PWM sysfs interface are used directly (no pigpio, wiringPi or libgpiod), so it works on the Pi 5 too, and no root rights are needed, only the `gpio` group.
* `"chip" : "simulate"` gives GPIO lines in memory, to try a configuration without hardware.

## Documentation

The manual is at <https://grodansparadis.github.io/vscpl2drv-rpigpio> and [as a PDF](https://github.com/grodansparadis/vscpl2drv-rpigpio/releases/download/docs-latest/vscpl2drv-rpigpio.pdf). The sources are in the [docs](./docs) folder.

## Install

Download the Debian package for your computer (arm64 for 64-bit Raspberry Pi OS, armhf for 32-bit, amd64 for a PC) from the [releases](https://github.com/grodansparadis/vscpl2drv-rpigpio/releases) and install it with `sudo apt install ./vscpl2drv-rpigpio_x.y.z_arm64.deb`.

## Build

```bash
sudo apt install build-essential cmake libssl-dev libexpat1-dev pandoc
./build-unix.sh
```

Everything else is fetched by CMake. `ctest --test-dir build` runs the tests. See [docs/build.md](./docs/build.md), which also shows how to cross-compile for the Raspberry Pi.

## Other sources of information

 * The VSCP site - https://www.vscp.org
 * The VSCP document site - https://docs.vscp.org/
 * VSCP discussions - https://github.com/grodansparadis/vscp/discussions

## License

The driver code is released under the [MIT license](./LICENSE). The documentation is licensed under Creative Commons BY 4.0.
