// rpigpio.h:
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
//  The main driver class of the GPIO driver: inputs that send events on
//  edges and at intervals, outputs and PWM channels that are set by events,
//  and a decision matrix that ties other events to actions.
// ----------------------------------------------------------------------------

#if !defined(VSCP_RPIGPIO_DRV_H__INCLUDED_)
#define VSCP_RPIGPIO_DRV_H__INCLUDED_


#include <atomic>
#include <chrono>
#include <list>
#include <mutex>
#include <thread>
#include <vector>
#include <string>

#include <pthread.h>
#include <stdio.h>
#include <string.h>

#include <semaphore.h>
#include <syslog.h>
#include <unistd.h>

#include <time.h>

#include <guid.h>
#include <vscp.h>

#include <nlohmann/json.hpp> // Needs C++11  -std=c++11

#include "spdlog/sinks/rotating_file_sink.h"
#include "spdlog/spdlog.h"

#include "gpio.h"
#include "pwm.h"

// https://github.com/nlohmann/json
using json = nlohmann::json;

// Maximum number of events in the send queue
const uint16_t MAX_ITEMS_IN_QUEUE = 32000;

#define DRIVER_COPYRIGHT "Copyright © 2000-2026 Ake Hedman, the VSCP Project, https://www.vscp.org"

typedef std::chrono::steady_clock::time_point timepoint_t;

// Placeholders in the data of a configured event
#define EVDATA_INDEX   -1 // "index"
#define EVDATA_ZONE    -2 // "zone"
#define EVDATA_SUBZONE -3 // "subzone"
#define EVDATA_VALUE   -4 // "value" (1 or 0, or the PWM level)

///////////////////////////////////////////////////////////////////////////////
// evdef_t
//
// An event the driver sends, as configured: class, type and data, where the
// data can have the placeholders above
//

struct evdef_t {
  bool bEnable;              // Send it
  uint16_t vscp_class;       // Class
  uint16_t vscp_type;        // Type
  std::vector<int> data;     // Data bytes, or EVDATA_* placeholders
  std::vector<uint8_t> guid; // Driver GUID if empty
};

///////////////////////////////////////////////////////////////////////////////
// input_t
//

struct input_t {
  std::string name;      // Name
  unsigned pin;          // Line offset
  uint8_t index;         // Index of its events
  uint8_t zone;          // Zone of its events
  uint8_t subzone;       // Subzone of its events
  gpioBias bias;         // Pull-up/down
  bool bActiveLow;       // Active when low
  uint8_t edges;         // Edges that send events
  uint32_t debounceUs;   // Debounce period
  evdef_t evRising;      // Sent on a rising (to active) edge
  evdef_t evFalling;     // Sent on a falling edge
  evdef_t evHigh;        // Sent by reports when active
  evdef_t evLow;         // Sent by reports when inactive
  double reportInterval; // Seconds between state reports (0 = none)
  timepoint_t nextReport; // Time of the next report
  bool bState;           // Last known state
};

///////////////////////////////////////////////////////////////////////////////
// output_t
//

struct output_t {
  std::string name;     // Name
  unsigned pin;         // Line offset
  uint8_t index;        // Index it answers to
  uint8_t zone;         // Zone it answers to
  uint8_t subzone;      // Subzone it answers to
  bool bActiveLow;      // Active when low
  gpioDrive drive;      // Drive mode
  bool bInitial;        // State when the driver starts
  int closeState;       // State when the driver stops: 0, 1 or -1 (leave)
  bool bState;          // Current state
  bool bPulse;          // A timed pulse is running
  timepoint_t pulseEnd; // End of the pulse
  bool bPulseReport;    // Report the state when the pulse ends
  evdef_t evOn;         // Sent when it is turned on
  evdef_t evOff;        // Sent when it is turned off
};

///////////////////////////////////////////////////////////////////////////////
// pwm_t
//

struct pwm_t {
  std::string name;    // Name
  std::string chip;    // pwmchip number or simulate
  unsigned channel;    // Channel
  uint8_t index;       // Index it answers to (DM)
  uint8_t zone;        // Zone it answers to
  uint8_t subzone;     // Subzone it answers to
  bool bServo;         // Servo: level 0-100 is a pulse of servo-min-us..servo-max-us at 50 Hz
  double frequency;    // Hz (PWM)
  double level;        // Duty cycle in percent, or servo position 0-100
  double servoMinUs;   // Servo pulse at level 0
  double servoMaxUs;   // Servo pulse at level 100
  bool bOn;            // Output on
  evdef_t evLevel;     // Sent when the level changes
  CPwm *ppwm;          // The channel
};

// Decision matrix actions
enum class dmAction { ON, OFF, TOGGLE, PULSE, STATUS, LEVEL, FREQUENCY, PWM_ON, PWM_OFF, REPORT };

///////////////////////////////////////////////////////////////////////////////
// dmrow_t
//
// A decision matrix row: an event that matches does the action on the targets
//

struct dmrow_t {
  int vscp_class;                   // Class, -1 = any
  int vscp_type;                    // Type, -1 = any
  int index;                        // Data byte 0 must be this or 255, -1 = any
  int zone;                         // Data byte 1 must be this or 255, -1 = any
  int subzone;                      // Data byte 2 must be this or 255, -1 = any
  int offset;                       // Data offset of index/zone/subzone (16 for CLASS2.LEVEL1)
  dmAction action;                  // What to do
  std::vector<std::string> targets; // Names of outputs, inputs or PWM channels ("*" = all)
  double param;                     // Pulse time (ms), level, frequency
  int paramByte;                    // Take param from this data byte, -1 = use param
};

///////////////////////////////////////////////////////////////////////////////
// CGpioDrv
//
// The main driver class. The VSCP driver API (see vscpl2drv-rpigpio.cpp)
// forwards all calls to an instance of this class.
//

class CGpioDrv {

public:
  CGpioDrv(void);
  ~CGpioDrv(void);

  /*!
    @brief Init and start the driver
    @param path Path to configuration file (or JSON configuration string)
    @param pguid Pointer to GUID for the driver
    @return VSCP_ERROR_SUCCESS if all is OK, otherwise VSCP error code.
  */
  int open(std::string &path, const uint8_t *pguid);

  /*!
    @brief Close the driver
    @return VSCP_ERROR_SUCCESS if all is OK, otherwise VSCP error code.
  */
  int close(void);

  /*!
    @brief Load configuration from file or JSON string
    @param path Path to configuration file or a JSON configuration string
    @return VSCP_ERROR_SUCCESS if all is OK, otherwise VSCP error code.
            VSCP_ERROR_PARSING if there is a parsing error.
  */
  int doLoadConfig(std::string &path);

  /*!
    @brief Save configuration to file
    @return VSCP_ERROR_SUCCESS if all is OK, otherwise VSCP error code.
  */
  int doSaveConfig(void);

  /*!
    @brief Start the driver worker thread
    @return VSCP_ERROR_SUCCESS if all is OK, otherwise VSCP error code.
  */
  int start(void);

  /*!
    @brief Stop the driver worker thread
    @return VSCP_ERROR_SUCCESS if all is OK, otherwise VSCP error code.
  */
  int stop(void);

  /*!
    @brief Restart the driver worker thread
    @return VSCP_ERROR_SUCCESS if all is OK, otherwise VSCP error code.
  */
  int restart(void);

  /*!
    @brief Add an event to the send queue (host --> driver --> device)

    Events written to the driver by the host application (for example the
    VSCP daemon) end up here. The worker thread picks them up and should
    deliver them to the device/service this driver interfaces.

    @param pEvent Pointer to the VSCP event. The driver takes over ownership
      of the event and will free it when it has been handled.
    @return VSCP_ERROR_SUCCESS on success, otherwise VSCP error code.
  */
  int addEvent2SendQueue(const vscpEvent *pEvent);

  /*!
    @brief Add an event to the receive queue (device --> driver --> host)

    Call this method when the device/service this driver interfaces has
    produced data that should be sent as a VSCP event to the host
    application.

    @param pEvent Pointer to the VSCP event. The driver takes over ownership
      of the event and will free it when it has been handled.
    @return VSCP_ERROR_SUCCESS on success, otherwise VSCP error code.
  */
  int addEvent2ReceiveQueue(const vscpEvent *pEvent);

  /*!
    @brief Add an event ex to the receive queue (device --> driver --> host)
    @param ex Reference to the VSCP event ex
    @return VSCP_ERROR_SUCCESS on success, otherwise VSCP error code.
  */
  int addEvent2ReceiveQueue(vscpEventEx &ex);

  /*!
    @brief Called by the worker thread when it starts
  */
  void workerStarted(void);

  /*!
    @brief Act on an event from the host (it has passed the rx-filter)
    @param pEvent The event
  */
  void handleHostEvent(const vscpEvent *pEvent);

  /*!
    @brief Periodic work, called by the worker thread between events
  */
  void poll(void);

  /*!
    @brief Read the inputs, outputs, pwm and dm sections of the configuration
  */
  void readIoConfig(void);

  /*!
    @brief Request the lines and open the PWM channels
    @return false if something could not be set up
  */
  bool openIo(void);

  /*!
    @brief Release the lines and close the PWM channels
  */
  void closeIo(void);

  /*!
    @brief Thread that waits for edges on the inputs
  */
  void inputThread(void);

  /*!
    @brief Handle an edge on an input
  */
  void handleEdge(const gpioEdge &edge);

  /*!
    @brief Send a configured event
    @param ev The event definition
    @param index, zone, subzone, value Values of the placeholders
    @param timestamp Time stamp in microseconds, 0 = now
  */
  void sendEvent(const evdef_t &ev, uint8_t index, uint8_t zone, uint8_t subzone, int value, uint32_t timestamp = 0);

  /*!
    @brief Read an event definition from the configuration
    @param j The configuration object (or null for the default)
    @param def The default
    @return The definition
  */
  evdef_t readEventDef(const json &j, const evdef_t &def);

  /*!
    @brief Set an output, and report it
  */
  void setOutput(output_t &out, bool bState);

  /*!
    @brief Start a timed pulse on an output
    @param out The output
    @param bOn Pulse on (else off)
    @param ms Length in milliseconds
    @param bReport Report the state at the start and the end of the pulse
  */
  void pulseOutput(output_t &out, bool bOn, uint64_t ms, bool bReport);

  /*!
    @brief Set the level (percent or servo position) of a PWM channel
  */
  void setPwmLevel(pwm_t &pwm, double level);

  /*!
    @brief Set the frequency of a PWM channel
  */
  void setPwmFrequency(pwm_t &pwm, double frequency);

  /*!
    @brief Turn a PWM channel on or off
  */
  void setPwmOn(pwm_t &pwm, bool bOn);

  /*!
    @brief Write period and duty of a PWM channel from its settings
  */
  bool applyPwm(pwm_t &pwm);

  /*!
    @brief Report the state of an input
  */
  void reportInput(input_t &in);

  /*!
    @brief Report the state of an output
  */
  void reportOutput(output_t &out);

  /*!
    @brief Handle CLASS1.CONTROL events addressed by index/zone/subzone
    @param pdata Data from the index byte on
    @param size Bytes from pdata
    @return true if the event was a control event the driver handles
  */
  bool handleControl(uint16_t type, const uint8_t *pdata, uint16_t size);

  /*!
    @brief Run the decision matrix on an event
  */
  void runDm(const vscpEvent *pEvent);

  /*!
    @brief Do a decision matrix action
  */
  void doAction(const dmrow_t &row, const vscpEvent *pEvent);

public:
  /// Parsed Config file
  json m_j_config;

  // ------------------------------------------------------------------------

  // * * * Configuration

  /// Path to configuration file
  std::string m_path;

  /// True if config is remote writable
  bool m_bWriteEnable;

  /// Filters events we are not interested in
  vscpEventFilter m_rxfilter;

  /////////////////////////////////////////////////////////
  //                        GPIO
  /////////////////////////////////////////////////////////

  std::string m_chipName;            // GPIO chip (auto)
  uint8_t m_zone;                    // Default zone
  uint8_t m_subzone;                 // Default subzone
  bool m_bControlEvents;             // Act on CLASS1.CONTROL events
  bool m_bReportState;               // Report output changes
  bool m_bReportOnStart;             // Report all states at start
  bool m_bDmOwnEvents;               // Run the driver's own events through the DM
  int m_dmDepth;                     // > 0 while the DM runs (no own events then)
  json m_j_inputs;                   // Inputs (configuration)
  json m_j_outputs;                  // Outputs (configuration)
  json m_j_pwm;                      // PWM channels (configuration)
  json m_j_dm;                       // Decision matrix (configuration)
  json m_j_simLinks;                 // Simulated links [output, input]

  CGpioChip m_chip;                  // The GPIO chip
  std::mutex m_ioMutex;              // Protects the I/O state
  std::vector<input_t> m_inputs;     // Inputs
  std::vector<output_t> m_outputs;   // Outputs
  std::vector<pwm_t> m_pwms;         // PWM channels
  std::vector<dmrow_t> m_dm;         // Decision matrix

  std::thread m_inputThread;         // Waits for edges
  std::atomic<bool> m_bInputQuit;    // Stops the input thread

  /////////////////////////////////////////////////////////
  //                      Logging
  /////////////////////////////////////////////////////////

  bool m_bEnableFileLog;                       // True to enable logging
  spdlog::level::level_enum m_fileLogLevel;    // log level
  std::string m_fileLogPattern;                // log file pattern
  std::string m_path_to_log_file;              // Path to logfile
  uint32_t m_max_log_size;                     // Max size for logfile before rotating occurs
  uint16_t m_max_log_files;                    // Max log files to keep
  bool m_bConsoleLogEnable;                    // True to enable logging to console
  spdlog::level::level_enum m_consoleLogLevel; // log level
  std::string m_consoleLogPattern;             // Console log pattern

  // ------------------------------------------------------------------------

  bool m_bQuit;  // Flag to indicate that the worker thread should quit
  bool m_bDebug; // Debug flag (gives extra debug output)
  cguid m_guid;  // Driver GUID

  sem_t m_semReceiveQueue; // Semaphore for receive queue
  pthread_mutex_t m_mutexReceiveQueue;   // Mutex for receive queue
  std::list<vscpEvent *> m_receiveQueue; // Receive queue

  sem_t m_semSendQueue; // Semaphore for send queue
  pthread_mutex_t m_mutexSendQueue;   // Mutex for send queue
  std::list<vscpEvent *> m_sendQueue; // Send queue

  pthread_t m_workerThread; // Worker thread for the driver

private:
  uint16_t m_maxQueueSize; // Max size of send/receive queues
};

#endif // !defined(VSCP_RPIGPIO_DRV_H__INCLUDED_)
