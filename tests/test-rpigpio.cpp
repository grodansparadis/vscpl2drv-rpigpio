// test-rpigpio.cpp
//
// Loads the driver through the VSCP Level II driver API with a simulated GPIO
// chip, where output GPIO 27 is wired to input GPIO 17, and checks outputs,
// timed pulses, input edges and reports, PWM levels, the decision matrix and
// the configurable events.
//
// Usage: test-rpigpio <path to the driver shared library>
//
// This file is part of the VSCP (https://www.vscp.org)
//
// The MIT License (MIT)
//
// Copyright © 2000-2026 Ake Hedman and contributors, the VSCP Project
// <info@vscp.org>
//

#include <dlfcn.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include <algorithm>
#include <chrono>
#include <string>
#include <thread>
#include <vector>

#include <vscp.h>
#include <vscp-class.h>
#include <vscp-type.h>

// The driver API
typedef long (*fnOpen)(const char *, const char *);
typedef int (*fnClose)(long);
typedef int (*fnWrite)(long, const vscpEvent *, unsigned long);
typedef int (*fnRead)(long, vscpEvent *, unsigned long);
typedef unsigned long (*fnGetVersion)(void);

static fnOpen pOpen;
static fnClose pClose;
static fnWrite pWrite;
static fnRead pRead;
static fnGetVersion pGetVersion;

static int g_failed = 0;
static int g_passed = 0;

// The driver's GUID
static const uint8_t g_guid[16] = { 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFC,
                                    0x11, 0x22, 0x33, 0x44, 0x55, 0x66, 0x00, 0x03 };

// An event from the driver: class, type and data
struct ev_t {
  uint16_t c;
  uint16_t t;
  std::vector<uint8_t> d;
  bool operator==(const ev_t &o) const { return (c == o.c) && (t == o.t) && (d == o.d); }
  std::string str(void) const
  {
    std::string s = std::to_string(c) + "," + std::to_string(t) + ":";
    for (uint8_t b : d) {
      s += " " + std::to_string(b);
    }
    return s;
  }
};

static void
check(bool ok, const std::string &what)
{
  if (ok) {
    g_passed++;
    printf("PASS: %s\n", what.c_str());
  }
  else {
    g_failed++;
    printf("FAIL: %s\n", what.c_str());
  }
}

static const char *g_logging =
  "\"logging\" : { \"console-enable-log\" : false, \"file-enable-log\" : false }";

// The standard test configuration
static std::string
config(const std::string &extra = "")
{
  return std::string("{ \"chip\" : \"simulate\", \"simulate-links\" : [ [27, 17] ], ") +
         "\"inputs\" : [ { \"name\" : \"in\", \"pin\" : 17, \"index\" : 10, \"bias\" : \"pull-down\" } ], " +
         "\"outputs\" : [ { \"name\" : \"relay\", \"pin\" : 27, \"index\" : 0 }, " +
         "{ \"name\" : \"led\", \"pin\" : 22, \"index\" : 1, \"zone\" : 2, \"subzone\" : 3 } ], " +
         "\"pwm\" : [ { \"name\" : \"dimmer\", \"chip\" : \"simulate\", \"channel\" : 0, \"index\" : 4 } ], " +
         "\"dm\" : [ { \"class\" : 20, \"type\" : 3, \"index\" : 5, \"action\" : \"toggle\", \"target\" : \"led\" }, " +
         "{ \"class\" : 30, \"type\" : 0, \"action\" : \"level\", \"target\" : \"dimmer\", \"param-byte\" : 3 }, " +
         "{ \"class\" : 30, \"type\" : 0, \"index\" : 9, \"action\" : \"pulse\", \"target\" : [\"relay\"], \"param\" : 100 } ], " +
         extra + g_logging + " }";
}

static void
send(long h, uint16_t vscp_class, uint16_t vscp_type, const std::vector<uint8_t> &data)
{
  vscpEvent ev;
  memset(&ev, 0, sizeof(ev));
  ev.head       = VSCP_PRIORITY_NORMAL;
  ev.vscp_class = vscp_class;
  ev.vscp_type  = vscp_type;
  ev.sizeData   = static_cast<uint16_t>(data.size());
  ev.pdata      = ev.sizeData ? const_cast<uint8_t *>(data.data()) : NULL;
  if (0 != pWrite(h, &ev, 100)) {
    check(false, "VSCPWrite");
  }
}

// All events from the driver within ms milliseconds
static std::vector<ev_t>
collect(long h, int ms)
{
  std::vector<ev_t> evs;
  auto end = std::chrono::steady_clock::now() + std::chrono::milliseconds(ms);
  while (std::chrono::steady_clock::now() < end) {
    vscpEvent ev;
    memset(&ev, 0, sizeof(ev));
    if (0 == pRead(h, &ev, 50)) {
      evs.push_back({ ev.vscp_class, ev.vscp_type, std::vector<uint8_t>(ev.pdata, ev.pdata + ev.sizeData) });
      delete[] ev.pdata;
    }
  }
  return evs;
}

// The events must be these, in any order
static void
expect(long h, std::vector<ev_t> want, const std::string &what, int ms = 300)
{
  std::vector<ev_t> got = collect(h, ms);
  bool ok               = (got.size() == want.size());
  for (const ev_t &w : want) {
    ok = ok && (std::find(got.begin(), got.end(), w) != got.end());
  }
  if (!ok) {
    for (const ev_t &g : got) {
      printf("      got %s\n", g.str().c_str());
    }
  }
  check(ok, what);
}

static ev_t
on(uint8_t index, uint8_t zone = 0, uint8_t subzone = 0)
{
  return { VSCP_CLASS1_INFORMATION, VSCP_TYPE_INFORMATION_ON, { index, zone, subzone } };
}

static ev_t
off(uint8_t index, uint8_t zone = 0, uint8_t subzone = 0)
{
  return { VSCP_CLASS1_INFORMATION, VSCP_TYPE_INFORMATION_OFF, { index, zone, subzone } };
}

static ev_t
level(uint8_t value)
{
  return { VSCP_CLASS1_INFORMATION, VSCP_TYPE_INFORMATION_LEVEL_CHANGED, { value, 0, 0 } };
}

int
main(int argc, char *argv[])
{
  // Unbuffered: if the test is stopped, what it printed is not lost
  setvbuf(stdout, NULL, _IONBF, 0);

  if (argc < 2) {
    fprintf(stderr, "Usage: %s <path to the driver>\n", argv[0]);
    return 2;
  }

  void *lib = dlopen(argv[1], RTLD_NOW);
  if (NULL == lib) {
    fprintf(stderr, "Failed to load %s: %s\n", argv[1], dlerror());
    return 2;
  }
  pOpen       = (fnOpen) dlsym(lib, "VSCPOpen");
  pClose      = (fnClose) dlsym(lib, "VSCPClose");
  pWrite      = (fnWrite) dlsym(lib, "VSCPWrite");
  pRead       = (fnRead) dlsym(lib, "VSCPRead");
  pGetVersion = (fnGetVersion) dlsym(lib, "VSCPGetVersion");
  if (!pOpen || !pClose || !pWrite || !pRead || !pGetVersion) {
    fprintf(stderr, "The driver does not have the Level II driver API\n");
    return 2;
  }
  printf("Driver version 0x%08lX\n", pGetVersion());

  long h = pOpen(config().c_str(), (const char *) g_guid);
  check(0 != h, "VSCPOpen with a simulated GPIO chip");
  if (0 == h) {
    return 1;
  }
  expect(h, {}, "Nothing is sent at start (report-on-start is off)");

  // ---- Outputs, and the input wired to output 0 ----

  send(h, VSCP_CLASS1_CONTROL, VSCP_TYPE_CONTROL_TURNON, { 0, 0, 0 });
  expect(h, { on(0), on(10) }, "TurnOn index 0: output reports On 0, the wired input's rising edge On 10");

  send(h, VSCP_CLASS1_CONTROL, VSCP_TYPE_CONTROL_TURNOFF, { 0, 255, 255 });
  expect(h, { off(0), off(10) }, "TurnOff index 0 (all zones): Off 0 and the falling edge Off 10");

  send(h, VSCP_CLASS1_CONTROL, VSCP_TYPE_CONTROL_TOGGLE_STATE, { 1, 2, 3 });
  expect(h, { on(1, 2, 3) }, "Toggle index 1, zone 2, subzone 3: On");

  send(h, VSCP_CLASS1_CONTROL, VSCP_TYPE_CONTROL_TURNON, { 1, 0, 0 });
  expect(h, {}, "TurnOn index 1 in zone 0: not for the output in zone 2");

  send(h, VSCP_CLASS1_CONTROL, VSCP_TYPE_CONTROL_TURNOFF, { 7, 0, 0 });
  expect(h, {}, "TurnOff index 7: no such output");

  // ---- Timed pulse ----

  send(h, VSCP_CLASS1_CONTROL, VSCP_TYPE_CONTROL_TIMED_PULSE_ON, { 0, 0, 0, 0x01, 0, 0, 0, 200 });
  expect(h, { on(0), on(10) }, "Timed pulse on 200 ms: on at once", 120);
  expect(h, { off(0), off(10) }, "... and off after the pulse", 400);

  // ---- Sync: report the states ----

  send(h, VSCP_CLASS1_CONTROL, VSCP_TYPE_CONTROL_SYNC, { 255, 255, 255 });
  expect(h, { off(10), off(0), on(1, 2, 3) }, "Sync for all: input and outputs report their state");

  send(h, VSCP_CLASS1_CONTROL, VSCP_TYPE_CONTROL_SYNC, { 10, 0, 0 });
  expect(h, { off(10) }, "Sync index 10: the input only");

  // ---- PWM ----

  send(h, VSCP_CLASS1_CONTROL, VSCP_TYPE_CONTROL_CHANGE_LEVEL, { 40, 0, 0 });
  expect(h, { level(40) }, "Change level 40: PWM reports Level Changed 40");

  send(h, VSCP_CLASS1_CONTROL, VSCP_TYPE_CONTROL_CHANGE_LEVEL, { 250, 0, 0 });
  expect(h, { level(100) }, "Change level 250: clamped to 100");

  // ---- Decision matrix ----

  send(h, VSCP_CLASS1_INFORMATION, VSCP_TYPE_INFORMATION_ON, { 5, 0, 0 });
  expect(h, { off(1, 2, 3) }, "DM: On index 5 toggles the led (off)");

  send(h, VSCP_CLASS1_INFORMATION, VSCP_TYPE_INFORMATION_ON, { 6, 0, 0 });
  expect(h, {}, "DM: On index 6 does nothing");

  send(h, VSCP_CLASS1_CONTROL, VSCP_TYPE_CONTROL_GENERAL, { 0, 0, 0, 75 });
  expect(h, { level(75) }, "DM: level from data byte 3 (75)");

  send(h, VSCP_CLASS1_CONTROL, VSCP_TYPE_CONTROL_GENERAL, { 9, 0, 0, 20 });
  std::vector<ev_t> got = collect(h, 400);
  check((std::count(got.begin(), got.end(), level(20)) == 1) && (std::count(got.begin(), got.end(), on(0)) == 1) &&
          (std::count(got.begin(), got.end(), off(0)) == 1),
        "DM: two rows match index 9: level 20 and a 100 ms pulse on the relay");

  // ---- CLASS2.LEVEL1.CONTROL with the GUID ----

  std::vector<uint8_t> d(g_guid, g_guid + 16);
  d.insert(d.end(), { 1, 2, 3 });
  send(h, VSCP_CLASS2_LEVEL1_CONTROL, VSCP_TYPE_CONTROL_TURNON, d);
  expect(h, { on(1, 2, 3) }, "CLASS2.LEVEL1.CONTROL TurnOn with the driver's GUID");

  d[15] ^= 0xFF;
  send(h, VSCP_CLASS2_LEVEL1_CONTROL, VSCP_TYPE_CONTROL_TURNOFF, d);
  expect(h, {}, "CLASS2.LEVEL1.CONTROL with another GUID: ignored");

  pClose(h);

  // ---- Configured events, reports and close state ----

  std::string cfg = std::string("{ \"chip\" : \"simulate\", \"simulate-links\" : [ [27, 17] ], \"report-on-start\" : true, ") +
                    "\"inputs\" : [ { \"pin\" : 17, \"index\" : 3, \"report-interval\" : 0.3, " +
                    "\"event-rising\" : { \"class\" : 20, \"type\" : 1, \"data\" : [ \"index\", \"zone\", \"subzone\", 7 ] }, " +
                    "\"event-falling\" : false, " +
                    "\"event-high\" : { \"class\" : 20, \"type\" : 42, \"data\" : [ \"value\" ] }, " +
                    "\"event-low\" : { \"class\" : 20, \"type\" : 42, \"data\" : [ \"value\" ] } } ], " +
                    "\"outputs\" : [ { \"pin\" : 27, \"index\" : 0, \"initial-state\" : \"on\", " +
                    "\"event-on\" : { \"class\" : 20, \"type\" : 3, \"data\" : [ \"index\", 99 ] } } ], " +
                    "\"report-state\" : true, " + g_logging + " }";
  h = pOpen(cfg.c_str(), (const char *) g_guid);
  check(0 != h, "VSCPOpen with configured events and a report interval");
  if (h) {
    ev_t state1 = { VSCP_CLASS1_INFORMATION, VSCP_TYPE_INFORMATION_STATE, { 1 } };
    ev_t outOn  = { VSCP_CLASS1_INFORMATION, VSCP_TYPE_INFORMATION_ON, { 0, 99 } };
    ev_t button = { VSCP_CLASS1_INFORMATION, VSCP_TYPE_INFORMATION_BUTTON, { 3, 0, 0, 7 } };

    expect(h, { state1, outOn }, "Report on start: input State 1 (initial-state on), output with its own event", 150);

    std::vector<ev_t> evs = collect(h, 1000);
    long n1               = std::count(evs.begin(), evs.end(), state1);
    printf("      %ld reports in 1 s\n", n1);
    check((n1 >= 2) && (n1 <= 4) && ((long) evs.size() == n1), "Input reports every 0.3 s with the configured event");

    send(h, VSCP_CLASS1_CONTROL, VSCP_TYPE_CONTROL_TURNOFF, { 0, 0, 0 });
    evs = collect(h, 200);
    check(std::count(evs.begin(), evs.end(), off(0)) == 1, "Output off: the default Off event");
    check(std::count_if(evs.begin(), evs.end(), [](const ev_t &e) { return e.t == VSCP_TYPE_INFORMATION_BUTTON; }) == 0,
          "Falling edge: no event (event-falling false)");

    send(h, VSCP_CLASS1_CONTROL, VSCP_TYPE_CONTROL_TURNON, { 0, 0, 0 });
    evs = collect(h, 200);
    check(std::count(evs.begin(), evs.end(), button) == 1, "Rising edge: the configured Button event with data 3,0,0,7");
    pClose(h);
  }

  // ---- The driver's own events through the decision matrix ----

  for (int own = 1; own >= 0; own--) {
    std::string c = std::string("{ \"chip\" : \"simulate\", \"simulate-links\" : [ [27, 17] ], ") +
                    "\"dm-own-events\" : " + (own ? "true" : "false") + ", " +
                    "\"inputs\" : [ { \"pin\" : 17, \"index\" : 10, \"edge\" : \"rising\", " +
                    "\"event-rising\" : { \"type\" : 1 } } ], " +
                    "\"outputs\" : [ { \"name\" : \"relay\", \"pin\" : 27, \"index\" : 0 }, " +
                    "{ \"name\" : \"led\", \"pin\" : 22, \"index\" : 1 } ], " +
                    "\"dm\" : [ { \"class\" : 20, \"type\" : 1, \"index\" : 10, \"action\" : \"toggle\", \"target\" : \"led\" }, " +
                    "{ \"class\" : 20, \"type\" : 3, \"action\" : \"toggle\", \"target\" : \"*\" } ], " +
                    g_logging + " }";
    h = pOpen(c.c_str(), (const char *) g_guid);
    check(0 != h, std::string("VSCPOpen with dm-own-events ") + (own ? "on" : "off"));
    if (h) {
      ev_t button = { VSCP_CLASS1_INFORMATION, VSCP_TYPE_INFORMATION_BUTTON, { 10, 0, 0 } };
      send(h, VSCP_CLASS1_CONTROL, VSCP_TYPE_CONTROL_TURNON, { 0, 0, 0 });
      if (own) {
        // The On events that the toggle causes do not run the second row
        expect(h, { on(0), button, on(1) }, "dm-own-events on: the input's Button event toggles the led, once");
      }
      else {
        expect(h, { on(0), button }, "dm-own-events off: the led is left alone");
      }
      pClose(h);
    }
  }

  // ---- control-events off ----

  h = pOpen(config("\"control-events\" : false, ").c_str(), (const char *) g_guid);
  check(0 != h, "VSCPOpen with control-events off");
  if (h) {
    send(h, VSCP_CLASS1_CONTROL, VSCP_TYPE_CONTROL_TURNON, { 0, 0, 0 });
    expect(h, {}, "control-events off: TurnOn ignored");
    send(h, VSCP_CLASS1_INFORMATION, VSCP_TYPE_INFORMATION_ON, { 5, 0, 0 });
    expect(h, { on(1, 2, 3) }, "... but the decision matrix still works");
    pClose(h);
  }

  // ---- Errors ----

  check(0 == pOpen((std::string("{ \"chip\" : \"simulate\", \"outputs\" : [ { \"pin\" : 99 } ], ") + g_logging + " }")
                     .c_str(),
                   (const char *) g_guid),
        "GPIO 99 on a 64-line chip: VSCPOpen fails");

  check(0 == pOpen((std::string("{ \"chip\" : \"/dev/no-such-chip\", \"outputs\" : [ { \"pin\" : 1 } ], ") + g_logging +
                    " }")
                     .c_str(),
                   (const char *) g_guid),
        "Missing GPIO chip: VSCPOpen fails");

  printf("\n%d passed, %d failed\n", g_passed, g_failed);
  return g_failed ? 1 : 0;
}
