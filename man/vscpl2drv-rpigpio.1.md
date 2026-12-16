% VSCPL2DRV-RPIGPIO(1) VSCP Level II driver
% Åke Hedman, Grodans Paradis AB
% December 2026

# NAME

vscpl2drv-rpigpio - VSCP Level II driver for GPIO inputs, outputs and PWM on the Raspberry Pi and Linux

# SYNOPSIS

**libvscpl2drv-rpigpio.so**

A VSCP Level II driver. It is loaded by the VSCP daemon (**vscpd**(8)), VSCP Works or any other program that uses the VSCP Level II driver API, and is configured with the JSON configuration file described below. The path of the configuration file is given to the driver when it is opened (**path-config** in the daemon's driver configuration).

# DESCRIPTION

The driver uses the GPIO pins of a Raspberry Pi (all models, 32-bit and 64-bit Raspberry Pi OS) or any other Linux computer, through the kernel's GPIO character device (*/dev/gpiochipN*, kernel 5.10 or later) and the PWM sysfs interface (*/sys/class/pwm*). No GPIO library is used.

**Inputs** send an event when they change: CLASS1.INFORMATION On (class 20, type 3) when they go active and Off (type 4) when they go inactive, with index, zone and subzone in data bytes 0-2. The kernel reports the edges, with bias (pull-up/down), active low and debounce. Inputs can also report their state at an interval.

**Outputs** are set by CLASS1.CONTROL (class 30) TurnOn (5), TurnOff (6), Toggle state (29), Timed pulse on (30) and Timed pulse off (31) with their index, zone and subzone in data bytes 0-2 (255 = all), or by CLASS2.LEVEL1.CONTROL (542) with the driver's GUID first. Each change is reported with On or Off. Sync (26) reports the states.

**PWM** channels take their level (0-100: duty cycle in percent, or a servo position) from CLASS1.CONTROL Change level (22), with zone and subzone in bytes 1 and 2, and report it with Level Changed (class 20, type 40).

The **decision matrix** (**dm**) ties any event to an action on named outputs, inputs or PWM channels: on, off, toggle, pulse, status, level, frequency, pwm-on, pwm-off or report. The driver's own input events go through it too (**dm-own-events**).

Every event the driver sends can be configured (class, type, data with the placeholders "index", "zone", "subzone" and "value", GUID) or turned off.

The chip **simulate** keeps the lines in memory; **simulate-links** connects outputs to inputs.

# CONFIGURATION

```json
{
    "debug" : false,
    "write" : false,
    "rx-filter" : "0,0,0,-,0,0,0,-",
    "max-queue-size" : 32000,
    "chip" : "auto",
    "zone" : 0,
    "subzone" : 0,
    "control-events" : true,
    "report-state" : true,
    "report-on-start" : false,
    "dm-own-events" : true,
    "inputs" : [
      {
        "name" : "button",
        "pin" : 17,
        "index" : 0,
        "bias" : "pull-up",
        "active-low" : true,
        "edge" : "both",
        "debounce" : 10,
        "report-interval" : 0
      }
    ],
    "outputs" : [
      {
        "name" : "relay",
        "pin" : 27,
        "index" : 0,
        "active-low" : false,
        "drive" : "push-pull",
        "initial-state" : "off",
        "close-state" : "off"
      },
      {
        "name" : "led",
        "pin" : 22,
        "index" : 1,
        "initial-state" : "off",
        "close-state" : "leave"
      }
    ],
    "pwm" : [],
    "dm" : [
      { "class" : 20, "type" : 3, "index" : 0, "action" : "toggle", "target" : "led" }
    ],
    "logging" : {
      "console-enable-log": false,
      "console-log-level" : "info",
      "console-pattern" : "[vscpl2drv-rpigpio %c] [%^%l%$] %v",
      "file-enable-log": true,
      "file-log-level" : "info",
      "file-pattern" : "[vscpl2drv-rpigpio %c] [%^%l%$] %v",
      "file-path" : "/var/log/vscp/vscpl2drv-rpigpio.log",
      "file-max-size" : 5242880,
      "file-max-files" : 7
    }
}
```

**chip**
:   GPIO chip: **auto** (the Raspberry Pi header found by its label, else gpiochip0), a number, gpiochipN, /dev/gpiochipN, a label, or **simulate**.

**zone**, **subzone**
:   Default zone and subzone.

**control-events**
:   Act on the CLASS1.CONTROL events above. Default true.

**report-state**
:   Report output and PWM changes. Default true.

**report-on-start**
:   Report all states when the driver starts. Default false.

**dm-own-events**
:   Run the driver's own input events through its decision matrix. Default true.

**inputs**
:   List of inputs: **pin**, **name**, **index**, **zone**, **subzone**, **bias** (pull-up, pull-down, disable, as-is), **active-low**, **edge** (both, rising, falling, none), **debounce** (ms, default 10), **report-interval** (s), **event-rising**, **event-falling**, **event-high**, **event-low**, **enable**.

**outputs**
:   List of outputs: **pin**, **name**, **index**, **zone**, **subzone**, **active-low**, **drive** (push-pull, open-drain, open-source), **initial-state** (on, off), **close-state** (on, off, leave), **event-on**, **event-off**, **enable**.

**pwm**
:   List of PWM channels: **chip**, **channel**, **name**, **index**, **zone**, **subzone**, **mode** (pwm, servo), **frequency** (Hz), **level** (0-100), **servo-min-us**, **servo-max-us**, **on**, **event-level**, **enable**.

**dm**
:   Decision matrix rows: **class**, **type**, **index**, **zone**, **subzone** (left out = any), **action**, **target** (a name, a list of names or "*"), **param**, **param-byte**, **enable**.

**debug**, **rx-filter**, **max-queue-size**, **write**, **logging**
:   As for all VSCP Level II drivers.

# EXAMPLES

Turn output index 0 on, and pulse output 1 for two seconds, from a VSCP tcp/ip link connection to the daemon:

    send 0,30,5,,,,-,0,0,0
    send 0,30,30,,,,-,1,0,0,2,0,0,0,2

# FILES

*/var/lib/vscp/drivers/level2/libvscpl2drv-rpigpio.so*
:   The driver.

*/usr/local/share/vscpl2drv-rpigpio/rpigpio.json*
:   Sample configuration.

*/dev/gpiochip\**
:   GPIO chips (the user needs read/write access, normally the **gpio** group).

*/sys/class/pwm/pwmchip\**
:   PWM chips (on a Raspberry Pi, set up with an overlay such as **dtoverlay=pwm-2chan**).

# SEE ALSO

**vscpd**(8), **gpioinfo**(1), **vscpl2drv-rpimax6675**(1), **vscpl2drv-rpilcd**(1)

The source code and the full documentation: <https://github.com/grodansparadis/vscpl2drv-rpigpio> and <https://grodansparadis.github.io/vscpl2drv-rpigpio>

The VSCP specification: <https://grodansparadis.github.io/vscp-doc-spec>

# COPYRIGHT

Copyright 2000-2026 Åke Hedman, Grodans Paradis AB. See the LICENSE file of the driver.
