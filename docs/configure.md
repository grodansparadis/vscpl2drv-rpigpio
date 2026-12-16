# Configure the driver

The driver is configured with a JSON file, or a JSON string given to the driver in place of the path to the file. Sample files are in the *resources/* folder of the repository, and */usr/local/share/vscpl2drv-rpigpio/rpigpio.json* is installed with the driver.

## Adding the driver to the VSCP daemon

Add the driver to the level II driver section of the VSCP daemon configuration file (default */etc/vscp/vscpd.json*):

```json
"drivers" : {
  "level2" : [
    {
      "enable" : true,
      "name" : "gpio",
      "path-driver" : "/var/lib/vscp/drivers/level2/libvscpl2drv-rpigpio.so",
      "path-config" : "/etc/vscp/rpigpio.json",
      "guid" : "FF:FF:FF:FF:FF:FF:FF:FC:88:99:AA:BB:CC:DD:EE:02"
    }
  ]
}
```

| Option | Description |
|--------|-------------|
| `enable` | The driver is loaded if `true`. |
| `name` | A name of your choice for the driver instance. |
| `path-driver` | Path to the driver. |
| `path-config` | Path to the driver configuration file (described below). |
| `guid` | GUID of the driver instance. The driver's events carry it, and CLASS2.LEVEL1.CONTROL events must be addressed to it. |

## The configuration file

The sample configuration: a button on GPIO 17, a relay on GPIO 27 and a LED on GPIO 22 that the button toggles.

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

### General

| Option | Default | Description |
|--------|---------|-------------|
| `chip` | `"auto"` | The GPIO chip: `auto` (the Raspberry Pi header, else gpiochip0), a number, `gpiochipN`, `/dev/gpiochipN`, a chip label, or `simulate`. |
| `zone`, `subzone` | 0 | Zone and subzone of inputs, outputs and PWM channels that do not set their own. |
| `control-events` | true | Act on [CLASS1.CONTROL events](./using.md#control-events) addressed by index, zone and subzone. Turn it off to use only the decision matrix. |
| `report-state` | true | Send an event when an output or PWM channel changes. |
| `report-on-start` | false | Send the state of all inputs, outputs and PWM channels when the driver starts. |
| `dm-own-events` | true | Run the events of the driver's own inputs (edges and reports) and timed pulse ends through its decision matrix too, so an input can switch an output on the same computer. Events that a host event or a DM action causes are not run through it again. |
| `debug` | false | Log every event, edge and change. |
| `rx-filter` | all | Filter for the events from the host the driver acts on. |
| `max-queue-size` | 32000 | Maximum number of events in the queues. |
| `write` | false | Not used. |

### Inputs

`inputs` is a list of inputs:

```json
"inputs" : [
  {
    "name" : "door",
    "pin" : 23,
    "index" : 2,
    "zone" : 1,
    "subzone" : 0,
    "bias" : "pull-up",
    "active-low" : true,
    "edge" : "both",
    "debounce" : 20,
    "report-interval" : 60,
    "event-rising" : { "class" : 20, "type" : 3, "data" : [ "index", "zone", "subzone" ] },
    "event-falling" : { "class" : 20, "type" : 4, "data" : [ "index", "zone", "subzone" ] }
  }
]
```

| Option | Default | Description |
|--------|---------|-------------|
| `pin` | (required) | GPIO number (the line offset on the chip). |
| `name` | in*N* | Name, used in the log and as a decision matrix target. |
| `index` | position in the list | Index of its events. |
| `zone`, `subzone` | general | Zone and subzone of its events. |
| `bias` | `"as-is"` | `pull-up`, `pull-down`, `disable` or `as-is` (leave the pin's bias). |
| `active-low` | false | The input is active (1) when the pin is low. Use it with `pull-up` for a button or contact to ground. |
| `edge` | `"both"` | Edges that send events: `both`, `rising`, `falling` or `none`. Rising means going active. |
| `debounce` | 10 | Debounce time in milliseconds (0 = none). The kernel debounces in software where the chip cannot. |
| `report-interval` | 0 | Seconds between reports of the input's state (0 = none). Decimals are allowed. |
| `event-rising` | CLASS1.INFORMATION On | Event sent when the input goes active, or `false` for none. |
| `event-falling` | CLASS1.INFORMATION Off | Event sent when the input goes inactive, or `false` for none. |
| `event-high` | `event-rising` | Event sent by reports and Sync when the input is active. |
| `event-low` | `event-falling` | Event sent by reports and Sync when the input is inactive. |
| `enable` | true | Set to false to leave the input out. |

The edge events carry the kernel's time stamp of the edge.

### Outputs

```json
"outputs" : [
  {
    "name" : "relay",
    "pin" : 27,
    "index" : 0,
    "zone" : 0,
    "subzone" : 0,
    "active-low" : false,
    "drive" : "push-pull",
    "initial-state" : "off",
    "close-state" : "off"
  }
]
```

| Option | Default | Description |
|--------|---------|-------------|
| `pin` | (required) | GPIO number. |
| `name` | out*N* | Name, used in the log and as a decision matrix target. |
| `index` | position in the list | Index the output answers to, and of its events. |
| `zone`, `subzone` | general | Zone and subzone the output answers to. |
| `active-low` | false | The output is on when the pin is low (relay boards that switch on a low input). |
| `drive` | `"push-pull"` | `push-pull`, `open-drain` or `open-source`. |
| `initial-state` | `"off"` | `on` or `off` when the driver starts. |
| `close-state` | `"leave"` | `on`, `off` or `leave` when the driver stops. |
| `event-on` | CLASS1.INFORMATION On | Event sent when the output turns on, or `false`. |
| `event-off` | CLASS1.INFORMATION Off | Event sent when the output turns off, or `false`. |
| `enable` | true | Set to false to leave the output out. |

### PWM

```json
"pwm" : [
  { "name" : "fan", "chip" : 0, "channel" : 0, "zone" : 3, "mode" : "pwm", "frequency" : 25000, "level" : 30 },
  { "name" : "valve", "chip" : 0, "channel" : 1, "zone" : 4, "mode" : "servo", "servo-min-us" : 1000, "servo-max-us" : 2000 }
]
```

| Option | Default | Description |
|--------|---------|-------------|
| `chip` | 0 | The PWM chip: a number, `pwmchipN` or `simulate`. |
| `channel` | 0 | Channel on the chip. |
| `name` | pwm*C.N* | Name, used in the log and as a decision matrix target. |
| `index` | position in the list | Index of its events. |
| `zone`, `subzone` | general | Zone and subzone it answers to. |
| `mode` | `"pwm"` | `pwm`: the level is the duty cycle in percent. `servo`: the level 0-100 is a pulse from `servo-min-us` to `servo-max-us` at 50 Hz. |
| `frequency` | 1000 (50 for servo) | Frequency in Hz. |
| `level` | 0 | Level when the driver starts (0-100). |
| `servo-min-us`, `servo-max-us` | 1000, 2000 | Servo pulse at level 0 and level 100, in microseconds. |
| `on` | true | Output on when the driver starts. |
| `event-level` | CLASS1.INFORMATION Level Changed | Event sent when the level changes, or `false`. |
| `enable` | true | Set to false to leave the channel out. |

### Decision matrix

`dm` is a list of rows. When an event from the host, or with `dm-own-events` one of the driver's own input events, matches a row, the row's action is done on its targets. All rows that match are run, after the [control events](./using.md#control-events).

```json
"dm" : [
  { "class" : 20, "type" : 3, "index" : 0, "zone" : 1, "action" : "toggle", "target" : "relay" },
  { "class" : 30, "type" : 22, "zone" : 5, "action" : "level", "target" : [ "fan" ], "param-byte" : 0 },
  { "class" : 30, "type" : 26, "action" : "report" }
]
```

| Option | Default | Description |
|--------|---------|-------------|
| `class` | any | Class of the event. |
| `type` | any | Type of the event. |
| `index`, `zone`, `subzone` | any | Data bytes 0, 1 and 2 of the event must have this value, or 255. For a CLASS2.LEVEL1 class (512-1023) the bytes after the 16-byte GUID are used. |
| `action` | (required) | What to do, see below. |
| `target` | none | Name, or list of names, of outputs, inputs or PWM channels. `"*"` is all. |
| `param` | 0 | Parameter of the action. |
| `param-byte` | none | Take the parameter from this data byte of the event instead. |
| `enable` | true | Set to false to leave the row out. |

| Action | Does |
|--------|------|
| `on`, `off`, `toggle` | Set the target outputs. |
| `pulse` | Turn the target outputs on for `param` milliseconds. |
| `status` | Report the state of the targets (inputs, outputs, PWM channels). |
| `level` | Set the level of the target PWM channels to `param` (0-100). |
| `frequency` | Set the frequency of the target PWM channels to `param` Hz. |
| `pwm-on`, `pwm-off` | Turn the target PWM channels on or off. |
| `report` | Report the state of all inputs and outputs. |

### Configured events

Everywhere an event can be configured, it is either `false` (send nothing) or an object:

```json
{ "class" : 20, "type" : 1, "data" : [ "index", "zone", "subzone", 7 ], "guid" : "FF:FF:FF:FF:FF:FF:FF:FC:00:00:00:00:00:00:00:01" }
```

| Key | Description |
|-----|-------------|
| `class`, `type` | Class and type. Numbers, or strings such as `"0x14"`. |
| `data` | The data bytes. A number is sent as it is; `"index"`, `"zone"` and `"subzone"` are replaced by the input's, output's or PWM channel's, and `"value"` by its state (1 or 0) or level. |
| `guid` | GUID of the event. The driver's GUID if left out. |
| `enable` | false to send nothing. |

Keys that are left out keep the default event's values, so `{ "type" : 1 }` turns the default On event into Button with the same data.

### Simulated GPIO

With `"chip" : "simulate"` the lines are in memory (64 lines) and `simulate-links` connects outputs to inputs, so an output change gives edges on the input:

```json
"chip" : "simulate",
"simulate-links" : [ [ 27, 17 ] ]
```

A PWM channel with `"chip" : "simulate"` keeps its settings in memory. The test of the driver uses this, and it is a way to try a configuration without hardware.

### Logging

| Option | Description |
|--------|-------------|
| `console-enable-log` | Log to the console. |
| `console-log-level` | off, critical, error, warn, info, debug or trace. |
| `console-pattern` | [spdlog pattern](https://github.com/gabime/spdlog/wiki/3.-Custom-formatting). |
| `file-enable-log` | Log to a file. |
| `file-log-level` | off, critical, error, warn, info, debug or trace. |
| `file-pattern` | spdlog pattern. |
| `file-path` | The log file. The user that runs the driver must be allowed to write it. |
| `file-max-size` | Size in bytes at which the file is rotated. |
| `file-max-files` | Number of rotated files kept. |

[filename](./bottom-copyright.md ':include')
