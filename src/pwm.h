// pwm.h:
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
// ----------------------------------------------------------------------------
//  One hardware PWM channel through the Linux PWM sysfs interface
//  (/sys/class/pwm/pwmchipN/pwmM). On a Raspberry Pi the PWM pins are set
//  up with an overlay, such as dtoverlay=pwm-2chan (GPIO 18 and 19).
//
//  The chip "simulate" keeps the settings in memory.
// ----------------------------------------------------------------------------

#if !defined(VSCP_PWM_H__INCLUDED_)
#define VSCP_PWM_H__INCLUDED_

#include <stdint.h>
#include <string>

#define PWM_SIMULATE "simulate"

///////////////////////////////////////////////////////////////////////////////
// CPwm
//

class CPwm {

public:
  CPwm(void);
  ~CPwm(void);

  /*!
    @brief Export and open a PWM channel
    @param chip pwmchip number, "pwmchipN" or "simulate"
    @param channel Channel on the chip
    @param errmsg Set to a description of the problem if the open fails
    @return true on success
  */
  bool open(const std::string &chip, unsigned channel, std::string &errmsg);

  /*!
    @brief Turn the output off and unexport the channel
  */
  void close(void);

  /*!
    @brief Set period and pulse width, and turn the output on
    @param periodNs Period in ns
    @param dutyNs Pulse width (high time) in ns, at most the period
    @return true on success
  */
  bool set(uint64_t periodNs, uint64_t dutyNs);

  /*!
    @brief Turn the output on or off
  */
  bool enable(bool bEnable);

  uint64_t getPeriod(void) const { return m_period; }
  uint64_t getDuty(void) const { return m_duty; }
  bool isEnabled(void) const { return m_bEnabled; }
  const std::string &getName(void) const { return m_name; }

private:
  bool writeAttr(const char *attr, const std::string &value);

  std::string m_name;     // pwmchipN/pwmM
  std::string m_dir;      // sysfs directory of the channel
  std::string m_chipDir;  // sysfs directory of the chip
  unsigned m_channel;     // Channel
  bool m_bOpen;           // Open
  bool m_bSimulate;       // Simulated channel
  bool m_bExported;       // Exported by us
  uint64_t m_period;      // Period (ns)
  uint64_t m_duty;        // Duty (ns)
  bool m_bEnabled;        // Output on
};

#endif // !defined(VSCP_PWM_H__INCLUDED_)
