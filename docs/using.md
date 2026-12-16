# Events and examples

## Control events

With `control-events` on (the default), the driver acts on these [CLASS1.CONTROL](https://grodansparadis.github.io/vscp-doc-spec/#/./class1.control) (class 30) events. Data byte 0 is the index, bytes 1 and 2 the zone and subzone; 255 in any of them means all, and bytes that are left out also match all. [CLASS2.LEVEL1.CONTROL](https://grodansparadis.github.io/vscp-doc-spec/#/./class2.level1.control) (class 542) with the driver's GUID in data bytes 0-15, and the same data after it, does the same.

| Type | Event | Does |
|------|-------|------|
| 5 | TurnOn | Turns the outputs with the index on. |
| 6 | TurnOff | Turns them off. |
| 29 | Toggle state | Toggles them. |
| 30 | Timed pulse on | Turns them on for a time, then off. Byte 3 is the control byte (bits 0-3 time unit: 0 µs, 1 ms, 2 s, 3 min, 4 h, 5 days), bytes 4-7 the time, MSB first. |
| 31 | Timed pulse off | Turns them off for a time, then on. |
| 26 | Sync | Reports the state of the inputs and outputs with the index. |
| 22 | Change level | Byte 0 is the level (0-100); sets the PWM channels in the zone and subzone of bytes 1 and 2. |

## Events the driver sends

| When | Event (default) | Data |
|------|-----------------|------|
| An input goes active | CLASS1.INFORMATION On (20, 3) | index, zone, subzone |
| An input goes inactive | CLASS1.INFORMATION Off (20, 4) | index, zone, subzone |
| An input report (interval, Sync, DM) | On or Off as above | index, zone, subzone |
| An output turns on | CLASS1.INFORMATION On (20, 3) | index, zone, subzone |
| An output turns off | CLASS1.INFORMATION Off (20, 4) | index, zone, subzone |
| A PWM level changes | CLASS1.INFORMATION Level Changed (20, 40) | level, zone, subzone |

All of them can be changed or turned off in the configuration, see [Configured events](./configure.md#configured-events). An input and an output can have the same index: give them different zones or indexes if the events must be told apart.

## Wiring

GPIO numbers are BCM numbers. Some on the 40-pin header of all Raspberry Pi models with 40 pins:

| GPIO | Header pin | GPIO | Header pin |
|------|------------|------|------------|
| 4 | 7 | 17 | 11 |
| 5 | 29 | 18 | 12 (PWM0) |
| 6 | 31 | 22 | 15 |
| 12 | 32 (PWM0) | 23 | 16 |
| 13 | 33 (PWM1) | 24 | 18 |
| 16 | 36 | 25 | 22 |
| 19 | 35 (PWM1) | 26 | 37 |
| 20 | 38 | 27 | 13 |
| 21 | 40 | | |

The pins take 3.3 V only. Drive relays and other loads through a transistor or a relay board, and never connect 5 V to an input.

## Examples

### A button that toggles a lamp

```json
"inputs" : [ { "name" : "button", "pin" : 17, "index" : 0, "bias" : "pull-up", "active-low" : true, "edge" : "rising", "debounce" : 30 } ],
"outputs" : [ { "name" : "lamp", "pin" : 27, "index" : 0 } ],
"dm" : [ { "class" : 20, "type" : 3, "index" : 0, "action" : "toggle", "target" : "lamp" } ]
```

The button is wired from GPIO 17 to ground. With `"edge" : "rising"` only a press sends an event. The button's own On event goes through the decision matrix (`dm-own-events`, on by default), so the lamp toggles at once, and the On event also goes to the daemon. The lamp's On/Off event tells the rest of the system its new state.

### A door contact reported every minute

```json
"inputs" : [ { "name" : "door", "pin" : 23, "index" : 1, "zone" : 4, "bias" : "pull-up", "active-low" : true, "debounce" : 50, "report-interval" : 60,
               "event-rising" : { "class" : 20, "type" : 8 }, "event-falling" : { "class" : 20, "type" : 7 } } ]
```

The contact is wired from GPIO 23 to ground and is closed when the door is closed, so the input is active then. Closed (type 8) and Opened (type 7) are sent when the door moves, and the state again every 60 seconds.

### A relay that follows a temperature alarm

```json
"outputs" : [ { "name" : "heater", "pin" : 27, "index" : 0, "zone" : 2, "close-state" : "off" } ],
"dm" : [
  { "class" : 1, "type" : 2, "zone" : 2, "action" : "off", "target" : "heater" },
  { "class" : 1, "type" : 13, "zone" : 2, "action" : "on", "target" : "heater" }
]
```

CLASS1.ALARM (class 1) Alarm occurred turns the heater off, Alarm reset turns it on again.

### A fan with a variable speed

```json
"pwm" : [ { "name" : "fan", "chip" : 0, "channel" : 0, "zone" : 3, "frequency" : 25000, "level" : 30 } ]
```

CLASS1.CONTROL Change level with data `70,3,0` sets the fan to 70 %, and the driver answers with Level Changed `70,3,0`.

### Sending events with vscp-send

From a VSCP tcp/ip link connection to the daemon, turn output index 0 on and pulse output 1 for two seconds:

```
send 0,30,5,,,,-,0,0,0
send 0,30,30,,,,-,1,0,0,2,0,0,0,2
```

[filename](./bottom-copyright.md ':include')
