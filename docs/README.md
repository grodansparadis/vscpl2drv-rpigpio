# vscpl2drv-rpigpio

<img src="images/logo_100.png" alt="VSCP logo" width="100">

**vscpl2drv-rpigpio** is a VSCP Level II driver for the GPIO pins of a Raspberry Pi, or of any other Linux computer.

* **Inputs** send events when they change. The kernel reports the edges, with debounce and pull-up/pull-down, so nothing is polled. Inputs can also report their state at an interval.
* **Outputs** are set by CLASS1.CONTROL events (TurnOn, TurnOff, Toggle state, timed pulses) and report each change.
* **PWM** channels set a duty cycle or a servo position from CLASS1.CONTROL Change level events.
* A **decision matrix** ties any other event to an action: on, off, toggle, pulse, status, level, frequency.
* Every event the driver sends can be configured: class, type and data, with the index, zone, subzone or value put in where you want them.
* Raspberry Pi 1 to 5 with 32-bit (armhf) or 64-bit (arm64) Raspberry Pi OS, and other Linux computers. The driver uses the kernel's GPIO character device (`/dev/gpiochipN`) and the PWM sysfs interface directly: no pigpio, wiringPi or libgpiod, and no root rights.
* A simulated GPIO chip, to try configurations without hardware.

The driver is loaded by the [VSCP daemon](https://github.com/grodansparadis/vscp), [VSCP Works](https://github.com/grodansparadis/vscp-works-qt) or any other program that uses the [VSCP Level II driver API](https://grodansparadis.github.io/vscp-doc-spec/#/./vscp_driver_interfaces).

* Driver version: ${/var/driver-name} ${/var/document-version}
* Document created: ${/var/creation-time}
* Source code: [GitHub](https://github.com/grodansparadis/vscpl2drv-rpigpio)
* Manual as PDF: [vscpl2drv-rpigpio.pdf](https://github.com/grodansparadis/vscpl2drv-rpigpio/releases/download/docs-latest/vscpl2drv-rpigpio.pdf)

## A quick example

A button between GPIO 17 and ground, and a relay on GPIO 27:

```json
"inputs" : [ { "name" : "button", "pin" : 17, "index" : 0, "bias" : "pull-up", "active-low" : true } ],
"outputs" : [ { "name" : "relay", "pin" : 27, "index" : 0 } ]
```

Pressing the button sends CLASS1.INFORMATION On (index 0), releasing it Off. CLASS1.CONTROL TurnOn with index 0 turns the relay on, and the driver answers with CLASS1.INFORMATION On. To let the button toggle the relay, add a decision matrix row (the driver's own events go through its decision matrix too):

```json
"dm" : [ { "class" : 20, "type" : 3, "index" : 0, "action" : "toggle", "target" : "relay" } ]
```

[filename](./bottom-copyright.md ':include')
