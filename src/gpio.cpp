// gpio.cpp:
//
// This file is part of the VSCP (https://www.vscp.org)
//
// The MIT License (MIT)
//
// Copyright © 2000-2026 Ake Hedman and contributors, the VSCP Project
// <info@vscp.org>
//
// Permission is hereby granted, free of charge, to any person obtaining a copy
// of this software and associated documentation files (the "Software"), to deal
// in the Software without restriction, including without limitation the rights
// to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
// copies of the Software, and to permit persons to whom the Software is
// furnished to do so, subject to the following conditions:
//
// The above copyright notice and this permission notice shall be included in
// all copies or substantial portions of the Software.
//
// THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
// IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
// FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
// AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
// LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
// OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
// SOFTWARE.
//

#include <errno.h>
#include <fcntl.h>
#include <glob.h>
#include <poll.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <time.h>
#include <unistd.h>

#include <linux/gpio.h>

#include <chrono>

#include "gpio.h"

// Labels of the GPIO chip with the Raspberry Pi's 40-pin header
static const char *g_piLabels[] = {
  "pinctrl-rp1",     // Raspberry Pi 5
  "pinctrl-bcm2711", // Raspberry Pi 4, 400, CM4
  "pinctrl-bcm2835", // Raspberry Pi 1, 2, 3, Zero
  NULL
};

// Time now in ns, CLOCK_MONOTONIC like the kernel's edge time stamps
static uint64_t
nowNs(void)
{
  struct timespec ts;
  clock_gettime(CLOCK_MONOTONIC, &ts);
  return (uint64_t) ts.tv_sec * 1000000000ULL + (uint64_t) ts.tv_nsec;
}

// Read the label and line count of a chip. Returns false if it is no chip.
static bool
chipInfo(const std::string &path, std::string &label, unsigned &nLines)
{
  int fd = ::open(path.c_str(), O_RDWR | O_CLOEXEC);
  if (fd < 0) {
    return false;
  }
  struct gpiochip_info info;
  memset(&info, 0, sizeof(info));
  bool rv = (0 == ioctl(fd, GPIO_GET_CHIPINFO_IOCTL, &info));
  ::close(fd);
  if (rv) {
    label  = info.label;
    nLines = info.lines;
  }
  return rv;
}

///////////////////////////////////////////////////////////////////////////////
// Constructor/destructor
//

CGpioChip::CGpioChip(void)
{
  m_nLines    = 0;
  m_fd        = -1;
  m_bSimulate = false;
}

CGpioChip::~CGpioChip(void)
{
  close();
}

///////////////////////////////////////////////////////////////////////////////
// open
//

bool
CGpioChip::open(const std::string &chip, std::string &errmsg)
{
  close();

  if (GPIO_SIMULATE == chip) {
    m_bSimulate = true;
    m_path      = GPIO_SIMULATE;
    m_label     = GPIO_SIMULATE;
    m_nLines    = 64;
    return true;
  }

  // All chips with their labels
  std::vector<std::string> paths;
  glob_t g;
  if (0 == glob("/dev/gpiochip*", 0, NULL, &g)) {
    for (size_t i = 0; i < g.gl_pathc; i++) {
      paths.push_back(g.gl_pathv[i]);
    }
  }
  globfree(&g);

  std::string path;
  std::string label;
  unsigned n = 0;

  if (chip.empty() || ("auto" == chip)) {
    // The chip of the Raspberry Pi header, else the first chip
    for (int i = 0; (NULL != g_piLabels[i]) && path.empty(); i++) {
      for (const std::string &p : paths) {
        if (chipInfo(p, label, n) && (label == g_piLabels[i])) {
          path = p;
          break;
        }
      }
    }
    if (path.empty()) {
      path = "/dev/gpiochip0";
    }
  }
  else if (0 == chip.rfind("/dev/", 0)) {
    path = chip;
  }
  else if (0 == chip.rfind("gpiochip", 0)) {
    path = "/dev/" + chip;
  }
  else if (std::string::npos == chip.find_first_not_of("0123456789")) {
    path = "/dev/gpiochip" + chip;
  }
  else {
    // A label
    for (const std::string &p : paths) {
      if (chipInfo(p, label, n) && (label == chip)) {
        path = p;
        break;
      }
    }
    if (path.empty()) {
      errmsg = "No GPIO chip has the label '" + chip + "'";
      return false;
    }
  }

  m_fd = ::open(path.c_str(), O_RDWR | O_CLOEXEC);
  if (m_fd < 0) {
    errmsg = "Failed to open " + path + ": " + strerror(errno);
    if (EACCES == errno) {
      errmsg += " (add the user to the group that owns the device, normally gpio)";
    }
    return false;
  }

  struct gpiochip_info info;
  memset(&info, 0, sizeof(info));
  if (ioctl(m_fd, GPIO_GET_CHIPINFO_IOCTL, &info) < 0) {
    errmsg = path + " is not a GPIO chip: " + strerror(errno);
    ::close(m_fd);
    m_fd = -1;
    return false;
  }

  m_path   = path;
  m_label  = info.label;
  m_nLines = info.lines;
  return true;
}

///////////////////////////////////////////////////////////////////////////////
// close
//

void
CGpioChip::close(void)
{
  std::lock_guard<std::mutex> lock(m_mutex);
  for (auto &it : m_lines) {
    if (it.second.fd >= 0) {
      ::close(it.second.fd);
    }
  }
  m_lines.clear();
  m_links.clear();
  m_simEdges.clear();
  if (m_fd >= 0) {
    ::close(m_fd);
  }
  m_fd        = -1;
  m_bSimulate = false;
  m_nLines    = 0;
}

///////////////////////////////////////////////////////////////////////////////
// requestInput
//

bool
CGpioChip::requestInput(unsigned pin,
                        const std::string &consumer,
                        gpioBias bias,
                        bool bActiveLow,
                        uint8_t edges,
                        uint32_t debounceUs,
                        std::string &errmsg)
{
  if (pin >= m_nLines) {
    errmsg = "GPIO " + std::to_string(pin) + " is not on " + m_path + " (" + std::to_string(m_nLines) + " lines)";
    return false;
  }

  std::lock_guard<std::mutex> lock(m_mutex);
  if (m_lines.count(pin)) {
    errmsg = "GPIO " + std::to_string(pin) + " is used twice";
    return false;
  }

  line_t line;
  line.fd         = -1;
  line.bOutput    = false;
  line.bActiveLow = bActiveLow;
  line.edges      = edges;
  // A simulated input floats to its bias (pull-up: high)
  line.bPhys = (gpioBias::PULL_UP == bias);

  if (!m_bSimulate) {
    struct gpio_v2_line_request req;
    memset(&req, 0, sizeof(req));
    req.offsets[0] = pin;
    req.num_lines  = 1;
    strncpy(req.consumer, consumer.c_str(), sizeof(req.consumer) - 1);
    req.config.flags = GPIO_V2_LINE_FLAG_INPUT;
    if (bActiveLow) {
      req.config.flags |= GPIO_V2_LINE_FLAG_ACTIVE_LOW;
    }
    if (edges & GPIO_EDGE_RISING) {
      req.config.flags |= GPIO_V2_LINE_FLAG_EDGE_RISING;
    }
    if (edges & GPIO_EDGE_FALLING) {
      req.config.flags |= GPIO_V2_LINE_FLAG_EDGE_FALLING;
    }
    switch (bias) {
      case gpioBias::DISABLE:
        req.config.flags |= GPIO_V2_LINE_FLAG_BIAS_DISABLED;
        break;
      case gpioBias::PULL_UP:
        req.config.flags |= GPIO_V2_LINE_FLAG_BIAS_PULL_UP;
        break;
      case gpioBias::PULL_DOWN:
        req.config.flags |= GPIO_V2_LINE_FLAG_BIAS_PULL_DOWN;
        break;
      default:
        break;
    }
    if (debounceUs) {
      // The kernel debounces in software if the chip cannot
      req.config.num_attrs                      = 1;
      req.config.attrs[0].mask                  = 1;
      req.config.attrs[0].attr.id               = GPIO_V2_LINE_ATTR_ID_DEBOUNCE;
      req.config.attrs[0].attr.debounce_period_us = debounceUs;
    }
    if (edges) {
      req.event_buffer_size = 64;
    }

    if (ioctl(m_fd, GPIO_V2_GET_LINE_IOCTL, &req) < 0) {
      errmsg = "Failed to request GPIO " + std::to_string(pin) + " as input: " + strerror(errno);
      if (EBUSY == errno) {
        errmsg += " (another program or a kernel driver uses it)";
      }
      return false;
    }
    line.fd = req.fd;
  }

  m_lines[pin] = line;
  return true;
}

///////////////////////////////////////////////////////////////////////////////
// requestOutput
//

bool
CGpioChip::requestOutput(unsigned pin,
                         const std::string &consumer,
                         gpioDrive drive,
                         bool bActiveLow,
                         bool bInitial,
                         std::string &errmsg)
{
  if (pin >= m_nLines) {
    errmsg = "GPIO " + std::to_string(pin) + " is not on " + m_path + " (" + std::to_string(m_nLines) + " lines)";
    return false;
  }

  {
    std::lock_guard<std::mutex> lock(m_mutex);
    if (m_lines.count(pin)) {
      errmsg = "GPIO " + std::to_string(pin) + " is used twice";
      return false;
    }

    line_t line;
    line.fd         = -1;
    line.bOutput    = true;
    line.bActiveLow = bActiveLow;
    line.edges      = 0;
    line.bPhys      = bInitial != bActiveLow;

    if (!m_bSimulate) {
      struct gpio_v2_line_request req;
      memset(&req, 0, sizeof(req));
      req.offsets[0] = pin;
      req.num_lines  = 1;
      strncpy(req.consumer, consumer.c_str(), sizeof(req.consumer) - 1);
      req.config.flags = GPIO_V2_LINE_FLAG_OUTPUT;
      if (bActiveLow) {
        req.config.flags |= GPIO_V2_LINE_FLAG_ACTIVE_LOW;
      }
      if (gpioDrive::OPEN_DRAIN == drive) {
        req.config.flags |= GPIO_V2_LINE_FLAG_OPEN_DRAIN;
      }
      else if (gpioDrive::OPEN_SOURCE == drive) {
        req.config.flags |= GPIO_V2_LINE_FLAG_OPEN_SOURCE;
      }
      req.config.num_attrs                = 1;
      req.config.attrs[0].mask            = 1;
      req.config.attrs[0].attr.id         = GPIO_V2_LINE_ATTR_ID_OUTPUT_VALUES;
      req.config.attrs[0].attr.values     = bInitial ? 1 : 0;

      if (ioctl(m_fd, GPIO_V2_GET_LINE_IOCTL, &req) < 0) {
        errmsg = "Failed to request GPIO " + std::to_string(pin) + " as output: " + strerror(errno);
        if (EBUSY == errno) {
          errmsg += " (another program or a kernel driver uses it)";
        }
        return false;
      }
      line.fd = req.fd;
    }

    m_lines[pin] = line;
  }

  if (m_bSimulate) {
    std::lock_guard<std::mutex> lock(m_mutex);
    simSetPhys(pin, bInitial != bActiveLow);
  }
  return true;
}

///////////////////////////////////////////////////////////////////////////////
// setValue
//

bool
CGpioChip::setValue(unsigned pin, bool bValue)
{
  std::lock_guard<std::mutex> lock(m_mutex);
  auto it = m_lines.find(pin);
  if ((m_lines.end() == it) || !it->second.bOutput) {
    return false;
  }

  if (m_bSimulate) {
    simSetPhys(pin, bValue != it->second.bActiveLow);
    return true;
  }

  struct gpio_v2_line_values v;
  v.bits = bValue ? 1 : 0;
  v.mask = 1;
  return ioctl(it->second.fd, GPIO_V2_LINE_SET_VALUES_IOCTL, &v) >= 0;
}

///////////////////////////////////////////////////////////////////////////////
// getValue
//

bool
CGpioChip::getValue(unsigned pin, bool &bValue)
{
  std::lock_guard<std::mutex> lock(m_mutex);
  auto it = m_lines.find(pin);
  if (m_lines.end() == it) {
    return false;
  }

  if (m_bSimulate) {
    bValue = it->second.bPhys != it->second.bActiveLow;
    return true;
  }

  struct gpio_v2_line_values v;
  v.bits = 0;
  v.mask = 1;
  if (ioctl(it->second.fd, GPIO_V2_LINE_GET_VALUES_IOCTL, &v) < 0) {
    return false;
  }
  bValue = (v.bits & 1);
  return true;
}

///////////////////////////////////////////////////////////////////////////////
// waitEdges
//

bool
CGpioChip::waitEdges(int timeoutMs, std::vector<gpioEdge> &edges)
{
  if (m_bSimulate) {
    std::unique_lock<std::mutex> lock(m_mutex);
    if (m_simEdges.empty()) {
      m_simCond.wait_for(lock, std::chrono::milliseconds(timeoutMs));
    }
    while (!m_simEdges.empty()) {
      edges.push_back(m_simEdges.front());
      m_simEdges.pop_front();
    }
    return true;
  }

  // The inputs with edge events
  std::vector<struct pollfd> fds;
  std::vector<unsigned> pins;
  {
    std::lock_guard<std::mutex> lock(m_mutex);
    for (auto &it : m_lines) {
      if (!it.second.bOutput && it.second.edges && (it.second.fd >= 0)) {
        struct pollfd p;
        p.fd      = it.second.fd;
        p.events  = POLLIN | POLLPRI;
        p.revents = 0;
        fds.push_back(p);
        pins.push_back(it.first);
      }
    }
  }

  if (fds.empty()) {
    usleep(timeoutMs * 1000);
    return true;
  }

  int rv = ::poll(fds.data(), fds.size(), timeoutMs);
  if (rv < 0) {
    return (EINTR == errno);
  }

  for (size_t i = 0; i < fds.size(); i++) {
    if (!(fds[i].revents & (POLLIN | POLLPRI))) {
      continue;
    }
    struct gpio_v2_line_event ev[16];
    ssize_t n = read(fds[i].fd, ev, sizeof(ev));
    for (ssize_t k = 0; (n > 0) && (k < n / (ssize_t) sizeof(ev[0])); k++) {
      gpioEdge e;
      e.pin       = pins[i];
      e.bRising   = (GPIO_V2_LINE_EVENT_RISING_EDGE == ev[k].id);
      e.timestamp = ev[k].timestamp_ns;
      edges.push_back(e);
    }
  }
  return true;
}

///////////////////////////////////////////////////////////////////////////////
// simLink
//

void
CGpioChip::simLink(unsigned outPin, unsigned inPin)
{
  std::lock_guard<std::mutex> lock(m_mutex);
  m_links.insert({ outPin, inPin });
}

///////////////////////////////////////////////////////////////////////////////
// simSetPhys (m_mutex held)
//

void
CGpioChip::simSetPhys(unsigned pin, bool bPhys)
{
  auto it = m_lines.find(pin);
  if (m_lines.end() == it) {
    return;
  }
  line_t &line = it->second;
  bool bOld    = line.bPhys;
  line.bPhys   = bPhys;

  if (!line.bOutput && (bOld != bPhys)) {
    bool bRising = (bPhys != line.bActiveLow); // Logical value went to 1
    if ((bRising && (line.edges & GPIO_EDGE_RISING)) || (!bRising && (line.edges & GPIO_EDGE_FALLING))) {
      m_simEdges.push_back({ pin, bRising, nowNs() });
      m_simCond.notify_all();
    }
  }

  // Inputs linked to an output follow it
  if (line.bOutput) {
    auto range = m_links.equal_range(pin);
    for (auto l = range.first; l != range.second; ++l) {
      simSetPhys(l->second, bPhys);
    }
  }
}
