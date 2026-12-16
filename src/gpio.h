// gpio.h:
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
//  GPIO lines through the Linux GPIO character device (/dev/gpiochipN,
//  uAPI v2, kernel 5.10 or later): inputs with bias, active low, debounce
//  and edge events, and outputs with drive mode. Works on all Raspberry Pi
//  models (also the Pi 5) and on other Linux computers.
//
//  The chip "simulate" keeps the lines in memory. Its links connect an
//  output to an input, so tests can make edges.
// ----------------------------------------------------------------------------

#if !defined(VSCP_GPIO_H__INCLUDED_)
#define VSCP_GPIO_H__INCLUDED_

#include <stdint.h>

#include <condition_variable>
#include <deque>
#include <map>
#include <mutex>
#include <string>
#include <vector>

// Name of the simulated chip
#define GPIO_SIMULATE "simulate"

// Bias of an input
enum class gpioBias { AS_IS, DISABLE, PULL_UP, PULL_DOWN };

// Drive of an output
enum class gpioDrive { PUSH_PULL, OPEN_DRAIN, OPEN_SOURCE };

// Edges to report
#define GPIO_EDGE_RISING  0x01
#define GPIO_EDGE_FALLING 0x02

// An edge on an input
struct gpioEdge {
  unsigned pin;       // Line offset
  bool bRising;       // Rising (to active) or falling edge
  uint64_t timestamp; // Kernel time stamp, ns
};

///////////////////////////////////////////////////////////////////////////////
// CGpioChip
//

class CGpioChip {

public:
  CGpioChip(void);
  ~CGpioChip(void);

  /*!
    @brief Open a GPIO chip
    @param chip /dev/gpiochipN, gpiochipN, N, a chip label, "auto" (the
                Raspberry Pi header, else gpiochip0) or "simulate"
    @param errmsg Set to a description of the problem if the open fails
    @return true on success
  */
  bool open(const std::string &chip, std::string &errmsg);

  /*!
    @brief Release all lines and close the chip
  */
  void close(void);

  /*!
    @brief Name, label and number of lines of the open chip
  */
  const std::string &getPath(void) const { return m_path; }
  const std::string &getLabel(void) const { return m_label; }
  unsigned getLineCount(void) const { return m_nLines; }
  bool isSimulated(void) const { return m_bSimulate; }

  /*!
    @brief Request a line as input
    @param pin Line offset on the chip
    @param consumer Name shown by gpioinfo
    @param bias Pull-up/down
    @param bActiveLow Line is active (1) when low
    @param edges GPIO_EDGE_RISING | GPIO_EDGE_FALLING, or 0 for no events
    @param debounceUs Debounce period in microseconds (0 = none)
    @param errmsg Set if the request fails
    @return true on success
  */
  bool requestInput(unsigned pin,
                    const std::string &consumer,
                    gpioBias bias,
                    bool bActiveLow,
                    uint8_t edges,
                    uint32_t debounceUs,
                    std::string &errmsg);

  /*!
    @brief Request a line as output
    @param pin Line offset on the chip
    @param consumer Name shown by gpioinfo
    @param drive Push-pull, open drain or open source
    @param bActiveLow Line is active (1) when low
    @param bInitial Initial (logical) value
    @param errmsg Set if the request fails
    @return true on success
  */
  bool requestOutput(unsigned pin,
                     const std::string &consumer,
                     gpioDrive drive,
                     bool bActiveLow,
                     bool bInitial,
                     std::string &errmsg);

  /*!
    @brief Set the logical value of an output
  */
  bool setValue(unsigned pin, bool bValue);

  /*!
    @brief Read the logical value of a requested line
  */
  bool getValue(unsigned pin, bool &bValue);

  /*!
    @brief Wait for edges on the inputs
    @param timeoutMs Longest wait in milliseconds
    @param edges The edges, appended
    @return false on an error
  */
  bool waitEdges(int timeoutMs, std::vector<gpioEdge> &edges);

  /*!
    @brief Simulated chip: connect an output to an input
  */
  void simLink(unsigned outPin, unsigned inPin);

private:
  // A requested line
  struct line_t {
    int fd;          // Line request fd (-1 when simulated)
    bool bOutput;    // Output line
    bool bActiveLow; // Active low
    uint8_t edges;   // Edges to report
    bool bPhys;      // Simulated physical level
  };

  // Simulated chip: set the physical level of a line, and make edges
  void simSetPhys(unsigned pin, bool bPhys);

  std::string m_path;  // Device
  std::string m_label; // Chip label
  unsigned m_nLines;   // Number of lines
  int m_fd;            // Chip fd
  bool m_bSimulate;    // Simulated chip

  std::mutex m_mutex;                     // Protects the lines
  std::map<unsigned, line_t> m_lines;     // Requested lines by offset
  std::multimap<unsigned, unsigned> m_links; // Simulated output -> input
  std::deque<gpioEdge> m_simEdges;        // Simulated edges not yet taken
  std::condition_variable m_simCond;      // Signalled on a simulated edge
};

#endif // !defined(VSCP_GPIO_H__INCLUDED_)
