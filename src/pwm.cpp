// pwm.cpp:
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
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include <chrono>
#include <thread>

#include "pwm.h"

///////////////////////////////////////////////////////////////////////////////
// Constructor/destructor
//

CPwm::CPwm(void)
{
  m_channel   = 0;
  m_bOpen     = false;
  m_bSimulate = false;
  m_bExported = false;
  m_period    = 0;
  m_duty      = 0;
  m_bEnabled  = false;
}

CPwm::~CPwm(void)
{
  close();
}

// Write a value to a sysfs file
static bool
writeFile(const std::string &path, const std::string &value, int &err)
{
  int fd = ::open(path.c_str(), O_WRONLY | O_CLOEXEC);
  if (fd < 0) {
    err = errno;
    return false;
  }
  ssize_t n = write(fd, value.c_str(), value.length());
  err       = (n < 0) ? errno : 0;
  ::close(fd);
  return n == (ssize_t) value.length();
}

///////////////////////////////////////////////////////////////////////////////
// open
//

bool
CPwm::open(const std::string &chip, unsigned channel, std::string &errmsg)
{
  close();
  m_channel = channel;

  if (PWM_SIMULATE == chip) {
    m_name      = std::string(PWM_SIMULATE) + "/pwm" + std::to_string(channel);
    m_bSimulate = true;
    m_bOpen     = true;
    return true;
  }

  std::string c = chip;
  if (0 == c.rfind("pwmchip", 0)) {
    c = c.substr(7);
  }
  if (c.empty() || (std::string::npos != c.find_first_not_of("0123456789"))) {
    errmsg = "'" + chip + "' is not a PWM chip (a number, pwmchipN or simulate)";
    return false;
  }

  m_chipDir = "/sys/class/pwm/pwmchip" + c;
  m_dir     = m_chipDir + "/pwm" + std::to_string(channel);
  m_name    = "pwmchip" + c + "/pwm" + std::to_string(channel);

  struct stat st;
  if (0 != stat(m_chipDir.c_str(), &st)) {
    errmsg = m_chipDir + " does not exist (on a Raspberry Pi, add an overlay such as dtoverlay=pwm-2chan)";
    return false;
  }

  if (0 != stat(m_dir.c_str(), &st)) {
    int err = 0;
    if (!writeFile(m_chipDir + "/export", std::to_string(channel), err)) {
      errmsg = "Failed to export " + m_name + ": " + strerror(err);
      if (EACCES == err) {
        errmsg += " (add the user to the group that owns the PWM sysfs files, normally gpio)";
      }
      return false;
    }
    m_bExported = true;
  }

  // udev sets the permissions of a new channel a moment after the export
  int err = 0;
  for (int i = 0; i < 50; i++) {
    if (0 == access((m_dir + "/enable").c_str(), W_OK)) {
      err = 0;
      break;
    }
    err = errno;
    std::this_thread::sleep_for(std::chrono::milliseconds(20));
  }
  if (err) {
    errmsg = "No write access to " + m_dir + ": " + strerror(err);
    if (m_bExported) {
      writeFile(m_chipDir + "/unexport", std::to_string(channel), err);
      m_bExported = false;
    }
    return false;
  }

  m_bOpen = true;
  return true;
}

///////////////////////////////////////////////////////////////////////////////
// close
//

void
CPwm::close(void)
{
  if (m_bOpen && !m_bSimulate) {
    enable(false);
    if (m_bExported) {
      int err = 0;
      writeFile(m_chipDir + "/unexport", std::to_string(m_channel), err);
    }
  }
  m_bOpen     = false;
  m_bSimulate = false;
  m_bExported = false;
  m_bEnabled  = false;
  m_period    = 0;
  m_duty      = 0;
}

///////////////////////////////////////////////////////////////////////////////
// writeAttr
//

bool
CPwm::writeAttr(const char *attr, const std::string &value)
{
  if (m_bSimulate) {
    return true;
  }
  int err = 0;
  return writeFile(m_dir + "/" + attr, value, err);
}

///////////////////////////////////////////////////////////////////////////////
// set
//

bool
CPwm::set(uint64_t periodNs, uint64_t dutyNs)
{
  if (!m_bOpen || (0 == periodNs)) {
    return false;
  }
  if (dutyNs > periodNs) {
    dutyNs = periodNs;
  }

  bool rv = true;
  if (periodNs != m_period) {
    // The duty cycle may never be longer than the period: shorten it first
    // when the period gets shorter
    if (m_duty > periodNs) {
      rv = writeAttr("duty_cycle", std::to_string(0)) && rv;
      m_duty = 0;
    }
    rv = writeAttr("period", std::to_string(periodNs)) && rv;
    if (rv) {
      m_period = periodNs;
    }
  }
  if (rv && (dutyNs != m_duty)) {
    rv = writeAttr("duty_cycle", std::to_string(dutyNs));
    if (rv) {
      m_duty = dutyNs;
    }
  }
  return enable(true) && rv;
}

///////////////////////////////////////////////////////////////////////////////
// enable
//

bool
CPwm::enable(bool bEnable)
{
  if (!m_bOpen) {
    return false;
  }
  if (bEnable == m_bEnabled) {
    return true;
  }
  if (!writeAttr("enable", bEnable ? "1" : "0")) {
    return false;
  }
  m_bEnabled = bEnable;
  return true;
}
