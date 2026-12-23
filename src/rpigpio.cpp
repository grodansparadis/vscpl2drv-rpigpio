// rpigpio.cpp:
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
//  The main driver class of the GPIO driver. Inputs send events on edges
//  (from the kernel, no polling) and at intervals; outputs and PWM channels
//  are set by CLASS1.CONTROL events and by the decision matrix.
// ----------------------------------------------------------------------------


#include <fstream>
#include <algorithm>
#include <chrono>
#include <cmath>
#include <iostream>
#include <string>

#include <limits.h>
#include <stdlib.h>
#include <string.h>

#include <sys/stat.h>
#include <sys/types.h>
#include <unistd.h>

#include <vscp.h>
#include <vscphelper.h>

#include "spdlog/async.h"
#include "spdlog/sinks/rotating_file_sink.h"
#include "spdlog/sinks/stdout_color_sinks.h"

#include "rpigpio.h"

// Read an optional value from the configuration. A value of the wrong type or
// out of range is logged and the default is kept.
template<typename T>
static void
readConfigValue(const json &j, const char *name, T &value)
{
  if (!j.contains(name)) {
    return;
  }
  try {
    value = j[name].get<T>();
  }
  catch (const std::exception &ex) {
    spdlog::error("ReadConfig: Failed to read '{}' Error='{}'", name, ex.what());
  }
}

// Read a byte (0-255) from the configuration
static void
readConfigByte(const json &j, const char *name, uint8_t &value)
{
  int v = value;
  readConfigValue(j, name, v);
  if ((v < 0) || (v > 255)) {
    spdlog::error("ReadConfig: '{}' must be 0-255, is {}. {} is used.", name, v, value);
    return;
  }
  value = static_cast<uint8_t>(v);
}

// Read a port value (0-255) or -1 (leave the pins as they are)
static void
readConfigPortValue(const json &j, const char *name, int &value)
{
  int v = value;
  readConfigValue(j, name, v);
  if ((v < -1) || (v > 255)) {
    spdlog::error("ReadConfig: '{}' must be -1 or 0-255, is {}. {} is used.", name, v, value);
    return;
  }
  value = v;
}

// The driver's logger is the default spdlog logger of the library. When an
// instance is closed it is replaced by one without sinks, so a later
// instance in the same process (a driver restart, a failed open followed by
// a new one) can log and set up its own. spdlog::shutdown() is not used: it
// would destroy the thread pool another instance may still use.
static void
releaseLogger(void)
{
  spdlog::drop("logger");
  spdlog::drop("vscpl2drv-rpigpio-idle");
  spdlog::set_default_logger(std::make_shared<spdlog::logger>("vscpl2drv-rpigpio-idle"));
}

// Forward declaration of worker thread
void *
workerThread(void *pData);

////////////////////////////////////////////////////////////////////////////////
// Constructor
//

CGpioDrv::CGpioDrv(void)
{
  m_bQuit = false;


  vscp_clearVSCPFilter(&m_rxfilter); // Accept all events

  m_workerThread = 0;
  m_bDebug       = false;
  m_bWriteEnable = false;
  m_maxQueueSize = MAX_ITEMS_IN_QUEUE;

// Initialise semaphores
  sem_init(&m_semSendQueue, 0, 0);
  sem_init(&m_semReceiveQueue, 0, 0);

  // Initialise mutexes
  pthread_mutex_init(&m_mutexSendQueue, NULL);
  pthread_mutex_init(&m_mutexReceiveQueue, NULL);

  // Setting up logging defaults
  m_bConsoleLogEnable = true;
  m_consoleLogLevel   = spdlog::level::info;
  m_consoleLogPattern = "[vscpl2drv-rpigpio: %c] [%^%l%$] %v";

  m_bEnableFileLog = false;
  m_fileLogLevel   = spdlog::level::info;
  m_fileLogPattern = "[vscpl2drv-rpigpio: %c] [%^%l%$] %v";
  m_path_to_log_file = "/tmp/vscpl2drv-rpigpio.log";
  m_max_log_size  = 5242880; // 5 MB
  m_max_log_files = 7;

  // Init logging pool
  if (nullptr == spdlog::thread_pool()) {
    spdlog::init_thread_pool(8192, 1);
  }

  // Flush log every five seconds
  spdlog::flush_every(std::chrono::seconds(5));

  ////////////////////////////////////////////////////////
  //      Log files are configured in doLoadConfig      //
  ////////////////////////////////////////////////////////

  // GPIO defaults
  m_chipName       = "auto";
  m_zone           = 0;
  m_subzone        = 0;
  m_bControlEvents = true;
  m_bReportState   = true;
  m_bReportOnStart = false;
  m_bDmOwnEvents   = true;
  m_dmDepth        = 0;
  m_j_inputs       = json::array();
  m_j_outputs      = json::array();
  m_j_pwm          = json::array();
  m_j_dm           = json::array();
  m_j_simLinks     = json::array();
  m_bInputQuit     = false;
}

////////////////////////////////////////////////////////////////////////////////
// Destructor
//

CGpioDrv::~CGpioDrv(void)
{
  close();

  sem_destroy(&m_semSendQueue);
  sem_destroy(&m_semReceiveQueue);

  pthread_mutex_destroy(&m_mutexSendQueue);
  pthread_mutex_destroy(&m_mutexReceiveQueue);

  // Clear send queue
  while (!m_sendQueue.empty()) {
    vscpEvent *pEvent = m_sendQueue.front();
    m_sendQueue.pop_front();
    vscp_deleteEvent_v2(&pEvent);
  }

  // Clear receive queue
  while (!m_receiveQueue.empty()) {
    vscpEvent *pEvent = m_receiveQueue.front();
    m_receiveQueue.pop_front();
    vscp_deleteEvent_v2(&pEvent);
  }

}

////////////////////////////////////////////////////////////////////////////////
// open
//

int
CGpioDrv::open(std::string &path, const uint8_t *pguid)
{
  int rv;

  // Must have a valid GUID
  if (NULL == pguid) {
    return VSCP_ERROR_PARAMETER;
  }

  // Set GUID
  m_guid.getFromArray(pguid);

  // Save path for config file
  m_path = path;

  // Read configuration file
  if (VSCP_ERROR_SUCCESS != (rv = doLoadConfig(path))) {
    spdlog::error("[vscpl2drv-rpigpio] Failed to load configuration file.");
    return rv;
  }

  // Request the lines and open the PWM channels
  if (!openIo()) {
    closeIo();
    releaseLogger();
    return VSCP_ERROR_INIT_FAIL;
  }

  // Start the worker thread
  if (VSCP_ERROR_SUCCESS != start()) {
    spdlog::critical("[vscpl2drv-rpigpio] Failed to start driver.");
    closeIo();
    releaseLogger();
    return VSCP_ERROR_INIT_FAIL;
  }

  // Everything is OK
  m_bQuit = false;

  return VSCP_ERROR_SUCCESS;
}

////////////////////////////////////////////////////////////////////////////////
// close
//

int
CGpioDrv::close(void)
{
  // Do nothing if already terminated
  if (m_bQuit) {
    releaseLogger();
    return VSCP_ERROR_SUCCESS;
  }

  // Stop the worker thread
  stop();

  closeIo();

  releaseLogger();

  return VSCP_ERROR_SUCCESS;
}

///////////////////////////////////////////////////////////////////////////////
// doLoadConfig
//

int
CGpioDrv::doLoadConfig(std::string &path)
{
  // Take away possible whitespace
  vscp_trim(path);

  // If first character of path is "{" we expect path to be a JSON
  // configuration string for us to parse
  if ('{' == path.at(0)) {
    spdlog::info("Configuration appears to be a JSON string.");
    try {
      m_j_config = json::parse(path);
    }
    catch (json::parse_error) {
      spdlog::critical("Failed to parse JSON configuration.");
      return VSCP_ERROR_PARSING;
    }
    catch (std::exception &e) {
      spdlog::critical("Failed to parse configuration. Exception='{}'", e.what());
      return VSCP_ERROR_PARSING;
    }
    catch (...) {
      spdlog::critical("Failed to parse configuration due to unknown error.");
      return VSCP_ERROR_PARSING;
    }
  }
  // If path is a file read it
  else if (vscp_fileExists(path)) {
    spdlog::info("Configuration appears to be a file.");
    try {
      std::ifstream in(path, std::ifstream::in);
      in >> m_j_config;
    }
    catch (json::parse_error) {
      spdlog::critical("Failed to parse JSON configuration.");
      return VSCP_ERROR_PARSING;
    }
    catch (std::exception &e) {
      spdlog::critical("Failed to parse configuration. Exception='{}'", e.what());
      return VSCP_ERROR_PARSING;
    }
    catch (...) {
      spdlog::critical("Failed to parse configuration due to unknown error.");
      return VSCP_ERROR_PARSING;
    }
  }
  else {
    // Configuration file does not exist
    return VSCP_ERROR_PARAMETER;
  }

  // Enable extra debug output
  if (m_j_config.contains("debug")) {
    try {
      m_bDebug = m_j_config["debug"].get<bool>();
    }
    catch (const std::exception &ex) {
      spdlog::error("ReadConfig: Failed to read 'debug' Error='{0}'", ex.what());
    }
    catch (...) {
      spdlog::error("ReadConfig: Failed to read 'debug' due to unknown error.");
    }
  }
  else {
    spdlog::warn("ReadConfig: Failed to read 'debug' Defaults will be used.");
  }

  // write
  if (m_j_config.contains("write")) {
    try {
      m_bWriteEnable = m_j_config["write"].get<bool>();
    }
    catch (const std::exception &ex) {
      spdlog::error("ReadConfig: Failed to read 'write' Error='{0}'", ex.what());
    }
    catch (...) {
      spdlog::error("ReadConfig: Failed to read 'write' due to unknown error.");
    }
  }
  else {
    spdlog::warn("ReadConfig: Failed to read 'write' Defaults will be used.");
  }

  // Receive filter
  if (m_j_config.contains("rx-filter")) {
    try {
      std::string filter = m_j_config["rx-filter"].get<std::string>();
      if (!vscp_readFilterFromString(&m_rxfilter, filter.c_str())) {
        spdlog::error("ReadConfig: Failed to parse 'rx-filter' filter='{}'", filter);
      }
    }
    catch (const std::exception &ex) {
      spdlog::error("ReadConfig: Failed to read 'rx-filter' Error='{}'", ex.what());
    }
    catch (...) {
      spdlog::error("ReadConfig: Failed to read 'rx-filter' due to unknown error.");
    }
  }
  else {
    spdlog::warn("ReadConfig: Failed to read 'rx-filter' Defaults will be used.");
  }

  // Max queue size
  if (m_j_config.contains("max-queue-size")) {
    try {
      m_maxQueueSize = m_j_config["max-queue-size"].get<uint16_t>();
    }
    catch (const std::exception &ex) {
      spdlog::error("ReadConfig: Failed to read 'max-queue-size' Error='{}'", ex.what());
    }
    catch (...) {
      spdlog::error("ReadConfig: Failed to read 'max-queue-size' due to unknown error.");
    }
  }

  readIoConfig();

  ///////////////////////////////////////////////////////////////////////////
  //                             Logging
  ///////////////////////////////////////////////////////////////////////////

  if (m_j_config.contains("logging") && m_j_config["logging"].is_object()) {

    json j = m_j_config["logging"];

    // Logging: file-enable-log
    if (j.contains("file-enable-log")) {
      try {
        m_bEnableFileLog = j["file-enable-log"].get<bool>();
      }
      catch (const std::exception &ex) {
        spdlog::error("ReadConfig: Failed to read 'file-enable-log' Error='{}'", ex.what());
      }
      catch (...) {
        spdlog::error("ReadConfig: Failed to read 'file-enable-log' due to unknown error.");
      }
    }

    // Logging: file-log-level
    if (j.contains("file-log-level")) {
      std::string str;
      try {
        str = j["file-log-level"].get<std::string>();
      }
      catch (const std::exception &ex) {
        spdlog::error("ReadConfig: Failed to read 'file-log-level' Error='{0}'", ex.what());
      }
      catch (...) {
        spdlog::error("ReadConfig: Failed to read 'file-log-level' due to unknown error.");
      }
      vscp_makeLower(str);
      if (std::string::npos != str.find("off")) {
        m_fileLogLevel = spdlog::level::off;
      }
      else if (std::string::npos != str.find("critical")) {
        m_fileLogLevel = spdlog::level::critical;
      }
      else if (std::string::npos != str.find("err")) {
        m_fileLogLevel = spdlog::level::err;
      }
      else if (std::string::npos != str.find("warn")) {
        m_fileLogLevel = spdlog::level::warn;
      }
      else if (std::string::npos != str.find("info")) {
        m_fileLogLevel = spdlog::level::info;
      }
      else if (std::string::npos != str.find("debug")) {
        m_fileLogLevel = spdlog::level::debug;
      }
      else if (std::string::npos != str.find("trace")) {
        m_fileLogLevel = spdlog::level::trace;
      }
      else {
        spdlog::error("ReadConfig: LOGGING 'file-log-level' has invalid value [{}]. Default value used.", str);
      }
    }

    // Logging: file-pattern
    if (j.contains("file-pattern")) {
      try {
        m_fileLogPattern = j["file-pattern"].get<std::string>();
      }
      catch (const std::exception &ex) {
        spdlog::error("ReadConfig: Failed to read 'file-pattern' Error='{}'", ex.what());
      }
      catch (...) {
        spdlog::error("ReadConfig: Failed to read 'file-pattern' due to unknown error.");
      }
    }

    // Logging: file-path
    if (j.contains("file-path")) {
      try {
        m_path_to_log_file = j["file-path"].get<std::string>();
      }
      catch (const std::exception &ex) {
        spdlog::error("ReadConfig: Failed to read 'file-path' Error='{}'", ex.what());
      }
      catch (...) {
        spdlog::error("ReadConfig: Failed to read 'file-path' due to unknown error.");
      }
    }

    // Logging: file-max-size
    if (j.contains("file-max-size")) {
      try {
        m_max_log_size = j["file-max-size"].get<uint32_t>();
      }
      catch (const std::exception &ex) {
        spdlog::error("ReadConfig: Failed to read 'file-max-size' Error='{}'", ex.what());
      }
      catch (...) {
        spdlog::error("ReadConfig: Failed to read 'file-max-size' due to unknown error.");
      }
    }

    // Logging: file-max-files
    if (j.contains("file-max-files")) {
      try {
        m_max_log_files = j["file-max-files"].get<uint16_t>();
      }
      catch (const std::exception &ex) {
        spdlog::error("ReadConfig: Failed to read 'file-max-files' Error='{}'", ex.what());
      }
      catch (...) {
        spdlog::error("ReadConfig: Failed to read 'file-max-files' due to unknown error.");
      }
    }

    // Logging: console-enable-log
    if (j.contains("console-enable-log")) {
      try {
        m_bConsoleLogEnable = j["console-enable-log"].get<bool>();
      }
      catch (const std::exception &ex) {
        spdlog::error("ReadConfig: Failed to read 'console-enable-log' Error='{}'", ex.what());
      }
      catch (...) {
        spdlog::error("ReadConfig: Failed to read 'console-enable-log' due to unknown error.");
      }
    }

    // Logging: console-log-level
    if (j.contains("console-log-level")) {
      std::string str;
      try {
        str = j["console-log-level"].get<std::string>();
      }
      catch (const std::exception &ex) {
        spdlog::error("ReadConfig: Failed to read 'console-log-level' Error='{0}'", ex.what());
      }
      catch (...) {
        spdlog::error("ReadConfig: Failed to read 'console-log-level' due to unknown error.");
      }
      vscp_makeLower(str);
      if (std::string::npos != str.find("off")) {
        m_consoleLogLevel = spdlog::level::off;
      }
      else if (std::string::npos != str.find("critical")) {
        m_consoleLogLevel = spdlog::level::critical;
      }
      else if (std::string::npos != str.find("err")) {
        m_consoleLogLevel = spdlog::level::err;
      }
      else if (std::string::npos != str.find("warn")) {
        m_consoleLogLevel = spdlog::level::warn;
      }
      else if (std::string::npos != str.find("info")) {
        m_consoleLogLevel = spdlog::level::info;
      }
      else if (std::string::npos != str.find("debug")) {
        m_consoleLogLevel = spdlog::level::debug;
      }
      else if (std::string::npos != str.find("trace")) {
        m_consoleLogLevel = spdlog::level::trace;
      }
      else {
        spdlog::error("ReadConfig: LOGGING 'console-log-level' has invalid value [{}]. Default value used.", str);
      }
    }

    // Logging: console-pattern
    if (j.contains("console-pattern")) {
      try {
        m_consoleLogPattern = j["console-pattern"].get<std::string>();
      }
      catch (const std::exception &ex) {
        spdlog::error("ReadConfig: Failed to read 'console-pattern' Error='{}'", ex.what());
      }
      catch (...) {
        spdlog::error("ReadConfig: Failed to read 'console-pattern' due to unknown error.");
      }
    }

  } // Logging
  else {
    spdlog::info("ReadConfig: No logging has been setup.");
  }

  ///////////////////////////////////////////////////////////////////////////
  //                          Setup logger
  ///////////////////////////////////////////////////////////////////////////

  // Console log
  auto console_sink = std::make_shared<spdlog::sinks::stdout_color_sink_mt>();

  if (m_bConsoleLogEnable) {
    console_sink->set_level(m_consoleLogLevel);
    console_sink->set_pattern(m_consoleLogPattern);
  }
  else {
    // If disabled set to off
    console_sink->set_level(spdlog::level::off);
  }

  std::vector<spdlog::sink_ptr> sinks{ console_sink };

  // The file log, if it is enabled. A log file that cannot be opened must not
  // stop the driver (spdlog throws): it then logs to the console only.
  std::string fileLogError;
  if (m_bEnableFileLog) {
    try {
      auto rotating_file_sink = std::make_shared<spdlog::sinks::rotating_file_sink_mt>(m_path_to_log_file.c_str(), m_max_log_size, m_max_log_files);
      rotating_file_sink->set_level(m_fileLogLevel);
      rotating_file_sink->set_pattern(m_fileLogPattern);
      sinks.push_back(rotating_file_sink);
    }
    catch (const std::exception &ex) {
      fileLogError = ex.what();
    }
  }
  auto logger = std::make_shared<spdlog::async_logger>("logger",
                                                       sinks.begin(),
                                                       sinks.end(),
                                                       spdlog::thread_pool(),
                                                       spdlog::async_overflow_policy::block);
  // The sinks have the levels: the logger passes everything to them
  logger->set_level(spdlog::level::trace);
  spdlog::drop("logger"); // From an earlier configuration of this or another instance
  spdlog::register_logger(logger);
  spdlog::set_default_logger(logger);

  if (!fileLogError.empty()) {
    // Shown on the console even when the console log is off
    fprintf(stderr, "[vscpl2drv-rpigpio] No log file: %s\n", fileLogError.c_str());
    spdlog::error("No log file: {}", fileLogError);
  }

  spdlog::debug("Read configuration.");

  return VSCP_ERROR_SUCCESS;
}

///////////////////////////////////////////////////////////////////////////////
// doSaveConfig
//

int
CGpioDrv::doSaveConfig(void)
{
  // The driver has no settings that can be changed remotely
  return VSCP_ERROR_SUCCESS;
}

////////////////////////////////////////////////////////////////////////////////
// start
//

int
CGpioDrv::start(void)
{
  spdlog::debug("[vscpl2drv-rpigpio] Starting worker thread...");

  m_bQuit = false;

  if (pthread_create(&m_workerThread, NULL, workerThread, this)) {
    spdlog::error("[vscpl2drv-rpigpio] Unable to start the worker thread.");
    return VSCP_ERROR_ERROR;
  }

  return VSCP_ERROR_SUCCESS;
}

////////////////////////////////////////////////////////////////////////////////
// stop
//

int
CGpioDrv::stop(void)
{
  // Tell the thread it's time to quit
  m_bQuit = true;

  spdlog::debug("[vscpl2drv-rpigpio] Terminating worker thread.");

// Wait for thread to finish and clean up
  if (!m_workerThread) { // Check if thread was created
    // Not started
    return VSCP_ERROR_SUCCESS;
  }
  pthread_join(m_workerThread, NULL);
  m_workerThread = 0; // Reset thread ID

  spdlog::debug("[vscpl2drv-rpigpio] Terminated worker thread.");

  return VSCP_ERROR_SUCCESS;
}

///////////////////////////////////////////////////////////////////////////////
// restart
//

int
CGpioDrv::restart(void)
{
  if (VSCP_ERROR_SUCCESS != stop()) {
    spdlog::warn("[vscpl2drv-rpigpio] Failed to stop driver.");
  }

  if (VSCP_ERROR_SUCCESS != start()) {
    spdlog::warn("[vscpl2drv-rpigpio] Failed to start driver.");
  }

  return VSCP_ERROR_SUCCESS;
}

////////////////////////////////////////////////////////////////////
// addEvent2SendQueue
//
//  Add event to send queue (host --> driver --> device)
//

int
CGpioDrv::addEvent2SendQueue(const vscpEvent *pEvent)
{
  pthread_mutex_lock(&m_mutexSendQueue);
  if (m_maxQueueSize && (m_sendQueue.size() >= m_maxQueueSize)) {
    pthread_mutex_unlock(&m_mutexSendQueue);
    spdlog::warn("[vscpl2drv-rpigpio] Send queue full, dropping event.");
    return VSCP_ERROR_FIFO_FULL;
  }
  m_sendQueue.push_back((vscpEvent *) pEvent);
  sem_post(&m_semSendQueue);
  pthread_mutex_unlock(&m_mutexSendQueue);
  return VSCP_ERROR_SUCCESS;
}

//////////////////////////////////////////////////////////////////////
// addEvent2ReceiveQueue
//
//  Add event to receive queue (device --> driver --> host)
//

int
CGpioDrv::addEvent2ReceiveQueue(const vscpEvent *pEvent)
{
  pthread_mutex_lock(&m_mutexReceiveQueue);
  if (m_maxQueueSize && (m_receiveQueue.size() >= m_maxQueueSize)) {
    pthread_mutex_unlock(&m_mutexReceiveQueue);
    spdlog::warn("[vscpl2drv-rpigpio] Receive queue full, dropping event.");
    return VSCP_ERROR_FIFO_FULL;
  }
  m_receiveQueue.push_back((vscpEvent *) pEvent);
  pthread_mutex_unlock(&m_mutexReceiveQueue);
  sem_post(&m_semReceiveQueue);
  return VSCP_ERROR_SUCCESS;
}

//////////////////////////////////////////////////////////////////////
// addEvent2ReceiveQueue
//

int
CGpioDrv::addEvent2ReceiveQueue(vscpEventEx &ex)
{
  vscpEvent *pev = new vscpEvent();
  if (NULL == pev) {
    spdlog::error("[vscpl2drv-rpigpio] addEvent2ReceiveQueue - Unable to allocate event storage.");
    return VSCP_ERROR_MEMORY;
  }

  pev->pdata = NULL;

  if (!vscp_convertEventExToEvent(pev, &ex)) {
    spdlog::error("[vscpl2drv-rpigpio] Failed to convert event from ex to ev.");
    vscp_deleteEvent(pev);
    return VSCP_ERROR_ERROR;
  }

  // The rx-filter is for events from the host: the driver's own events
  // always go to the host
  if (VSCP_ERROR_SUCCESS != addEvent2ReceiveQueue(pev)) {
    vscp_deleteEvent(pev);
    return VSCP_ERROR_FIFO_FULL;
  }

  return VSCP_ERROR_SUCCESS;
}

///////////////////////////////////////////////////////////////////////////////
// Configuration helpers
//

// "on"/"off"/true/false/1/0 -> 1/0, "leave"/"as-is" -> -1
static int
readState(const json &j, const char *name, int def)
{
  if (!j.contains(name)) {
    return def;
  }
  const json &v = j[name];
  if (v.is_boolean()) {
    return v.get<bool>() ? 1 : 0;
  }
  if (v.is_number_integer()) {
    return v.get<int>() ? 1 : 0;
  }
  if (v.is_string()) {
    std::string s = v.get<std::string>();
    vscp_makeLower(s);
    if (("on" == s) || ("high" == s) || ("1" == s) || ("true" == s)) {
      return 1;
    }
    if (("off" == s) || ("low" == s) || ("0" == s) || ("false" == s)) {
      return 0;
    }
    if (("leave" == s) || ("as-is" == s) || ("keep" == s)) {
      return -1;
    }
  }
  spdlog::error("ReadConfig: '{}' must be on, off or leave. Default used.", name);
  return def;
}

// A string list from a string or an array of strings
static std::vector<std::string>
readNames(const json &j, const char *name)
{
  std::vector<std::string> names;
  if (!j.contains(name)) {
    return names;
  }
  if (j[name].is_string()) {
    names.push_back(j[name].get<std::string>());
  }
  else if (j[name].is_array()) {
    for (const json &n : j[name]) {
      if (n.is_string()) {
        names.push_back(n.get<std::string>());
      }
    }
  }
  return names;
}

// A number that may be a string ("0x1F")
static int
readNumber(const json &j, const char *name, int def)
{
  if (!j.contains(name)) {
    return def;
  }
  if (j[name].is_number_integer()) {
    return j[name].get<int>();
  }
  if (j[name].is_string()) {
    return static_cast<int>(vscp_readStringValue(j[name].get<std::string>()));
  }
  spdlog::error("ReadConfig: '{}' must be a number. Default used.", name);
  return def;
}

// The default event definition
static evdef_t
makeEventDef(uint16_t vscp_class, uint16_t vscp_type, std::vector<int> data)
{
  evdef_t ev;
  ev.bEnable    = true;
  ev.vscp_class = vscp_class;
  ev.vscp_type  = vscp_type;
  ev.data       = data;
  return ev;
}

///////////////////////////////////////////////////////////////////////////////
// readEventDef
//

evdef_t
CGpioDrv::readEventDef(const json &j, const evdef_t &def)
{
  evdef_t ev = def;
  if (j.is_null()) {
    return ev;
  }
  if (j.is_boolean()) {
    ev.bEnable = j.get<bool>();
    return ev;
  }
  if (!j.is_object()) {
    spdlog::error("ReadConfig: an event must be an object or false: {}", j.dump());
    return ev;
  }

  ev.bEnable    = j.value("enable", true);
  ev.vscp_class = static_cast<uint16_t>(readNumber(j, "class", ev.vscp_class));
  ev.vscp_type  = static_cast<uint16_t>(readNumber(j, "type", ev.vscp_type));

  if (j.contains("data")) {
    ev.data.clear();
    const json &d = j["data"];
    if (!d.is_array()) {
      spdlog::error("ReadConfig: event 'data' must be a list: {}", d.dump());
    }
    else {
      for (const json &b : d) {
        if (b.is_number_integer()) {
          ev.data.push_back(b.get<int>() & 0xFF);
        }
        else if (b.is_string()) {
          std::string s = b.get<std::string>();
          vscp_makeLower(s);
          if ("index" == s) {
            ev.data.push_back(EVDATA_INDEX);
          }
          else if ("zone" == s) {
            ev.data.push_back(EVDATA_ZONE);
          }
          else if ("subzone" == s) {
            ev.data.push_back(EVDATA_SUBZONE);
          }
          else if ("value" == s) {
            ev.data.push_back(EVDATA_VALUE);
          }
          else {
            ev.data.push_back(static_cast<int>(vscp_readStringValue(s)) & 0xFF);
          }
        }
      }
    }
  }

  if (j.contains("guid") && j["guid"].is_string()) {
    cguid guid;
    guid.getFromString(j["guid"].get<std::string>());
    ev.guid.assign(guid.getGUID(), guid.getGUID() + 16);
  }

  return ev;
}

///////////////////////////////////////////////////////////////////////////////
// readIoConfig
//

void
CGpioDrv::readIoConfig(void)
{
  readConfigValue(m_j_config, "chip", m_chipName);
  readConfigByte(m_j_config, "zone", m_zone);
  readConfigByte(m_j_config, "subzone", m_subzone);
  readConfigValue(m_j_config, "control-events", m_bControlEvents);
  readConfigValue(m_j_config, "report-state", m_bReportState);
  readConfigValue(m_j_config, "report-on-start", m_bReportOnStart);
  readConfigValue(m_j_config, "dm-own-events", m_bDmOwnEvents);

  const char *lists[] = { "inputs", "outputs", "pwm", "dm", "simulate-links" };
  json *pj[]          = { &m_j_inputs, &m_j_outputs, &m_j_pwm, &m_j_dm, &m_j_simLinks };
  for (int i = 0; i < 5; i++) {
    if (m_j_config.contains(lists[i])) {
      if (m_j_config[lists[i]].is_array()) {
        *pj[i] = m_j_config[lists[i]];
      }
      else {
        spdlog::error("ReadConfig: '{}' must be a list.", lists[i]);
      }
    }
  }
}

///////////////////////////////////////////////////////////////////////////////
// openIo
//

bool
CGpioDrv::openIo(void)
{
  std::string errmsg;
  bool rv = true;

  closeIo();

  bool bNeedChip = !m_j_inputs.empty() || !m_j_outputs.empty();
  if (bNeedChip) {
    if (!m_chip.open(m_chipName, errmsg)) {
      spdlog::critical("[vscpl2drv-rpigpio] {}", errmsg);
      return false;
    }
    spdlog::info("[vscpl2drv-rpigpio] GPIO chip {} ({}, {} lines).",
                 m_chip.getPath(),
                 m_chip.getLabel(),
                 m_chip.getLineCount());
  }

  // ---- Outputs (first, so simulated links reach the inputs) ----

  for (const json &j : m_j_outputs) {
    if (!j.is_object() || !j.value("enable", true)) {
      continue;
    }
    output_t out;
    out.pin        = static_cast<unsigned>(readNumber(j, "pin", -1));
    out.name       = j.value("name", "out" + std::to_string(out.pin));
    out.index      = static_cast<uint8_t>(m_outputs.size());
    out.zone       = m_zone;
    out.subzone    = m_subzone;
    out.bActiveLow = j.value("active-low", false);
    out.drive      = gpioDrive::PUSH_PULL;
    out.bInitial   = (1 == readState(j, "initial-state", 0));
    out.closeState = readState(j, "close-state", -1);
    out.bPulse     = false;
    out.bPulseReport = false;
    readConfigByte(j, "index", out.index);
    readConfigByte(j, "zone", out.zone);
    readConfigByte(j, "subzone", out.subzone);
    std::string drive = j.value("drive", std::string("push-pull"));
    vscp_makeLower(drive);
    if ("open-drain" == drive) {
      out.drive = gpioDrive::OPEN_DRAIN;
    }
    else if ("open-source" == drive) {
      out.drive = gpioDrive::OPEN_SOURCE;
    }
    else if ("push-pull" != drive) {
      spdlog::error("[vscpl2drv-rpigpio] Output '{}': 'drive' must be push-pull, open-drain or open-source.", out.name);
    }
    out.evOn  = readEventDef(j.value("event-on", json()),
                            makeEventDef(VSCP_CLASS1_INFORMATION,
                                         VSCP_TYPE_INFORMATION_ON,
                                         { EVDATA_INDEX, EVDATA_ZONE, EVDATA_SUBZONE }));
    out.evOff = readEventDef(j.value("event-off", json()),
                             makeEventDef(VSCP_CLASS1_INFORMATION,
                                          VSCP_TYPE_INFORMATION_OFF,
                                          { EVDATA_INDEX, EVDATA_ZONE, EVDATA_SUBZONE }));

    if (!m_chip.requestOutput(out.pin, "vscp:" + out.name, out.drive, out.bActiveLow, out.bInitial, errmsg)) {
      spdlog::error("[vscpl2drv-rpigpio] Output '{}': {}", out.name, errmsg);
      rv = false;
      continue;
    }
    out.bState = out.bInitial;
    m_outputs.push_back(out);
    spdlog::info("[vscpl2drv-rpigpio] Output '{}' on GPIO {}: index {}, zone {}, subzone {}, {}.",
                 out.name,
                 out.pin,
                 out.index,
                 out.zone,
                 out.subzone,
                 out.bState ? "on" : "off");
  }

  // ---- Inputs ----

  for (const json &j : m_j_inputs) {
    if (!j.is_object() || !j.value("enable", true)) {
      continue;
    }
    input_t in;
    in.pin            = static_cast<unsigned>(readNumber(j, "pin", -1));
    in.name           = j.value("name", "in" + std::to_string(in.pin));
    in.index          = static_cast<uint8_t>(m_inputs.size());
    in.zone           = m_zone;
    in.subzone        = m_subzone;
    in.bActiveLow     = j.value("active-low", false);
    in.bias           = gpioBias::AS_IS;
    in.edges          = GPIO_EDGE_RISING | GPIO_EDGE_FALLING;
    in.debounceUs     = 10000;
    in.reportInterval = 0;
    in.bState         = false;
    readConfigByte(j, "index", in.index);
    readConfigByte(j, "zone", in.zone);
    readConfigByte(j, "subzone", in.subzone);
    double debounceMs = 10;
    readConfigValue(j, "debounce", debounceMs);
    in.debounceUs = (debounceMs > 0) ? static_cast<uint32_t>(debounceMs * 1000) : 0;
    readConfigValue(j, "report-interval", in.reportInterval);

    std::string bias = j.value("bias", std::string("as-is"));
    vscp_makeLower(bias);
    if ("pull-up" == bias) {
      in.bias = gpioBias::PULL_UP;
    }
    else if ("pull-down" == bias) {
      in.bias = gpioBias::PULL_DOWN;
    }
    else if ("disable" == bias) {
      in.bias = gpioBias::DISABLE;
    }
    else if ("as-is" != bias) {
      spdlog::error("[vscpl2drv-rpigpio] Input '{}': 'bias' must be pull-up, pull-down, disable or as-is.", in.name);
    }

    std::string edge = j.value("edge", std::string("both"));
    vscp_makeLower(edge);
    if ("rising" == edge) {
      in.edges = GPIO_EDGE_RISING;
    }
    else if ("falling" == edge) {
      in.edges = GPIO_EDGE_FALLING;
    }
    else if ("none" == edge) {
      in.edges = 0;
    }
    else if ("both" != edge) {
      spdlog::error("[vscpl2drv-rpigpio] Input '{}': 'edge' must be both, rising, falling or none.", in.name);
    }

    evdef_t defOn  = makeEventDef(VSCP_CLASS1_INFORMATION,
                                 VSCP_TYPE_INFORMATION_ON,
                                 { EVDATA_INDEX, EVDATA_ZONE, EVDATA_SUBZONE });
    evdef_t defOff = makeEventDef(VSCP_CLASS1_INFORMATION,
                                  VSCP_TYPE_INFORMATION_OFF,
                                  { EVDATA_INDEX, EVDATA_ZONE, EVDATA_SUBZONE });
    in.evRising  = readEventDef(j.value("event-rising", json()), defOn);
    in.evFalling = readEventDef(j.value("event-falling", json()), defOff);
    in.evHigh    = readEventDef(j.value("event-high", json()), in.evRising);
    in.evLow     = readEventDef(j.value("event-low", json()), in.evFalling);

    if (!m_chip.requestInput(in.pin, "vscp:" + in.name, in.bias, in.bActiveLow, in.edges, in.debounceUs, errmsg)) {
      spdlog::error("[vscpl2drv-rpigpio] Input '{}': {}", in.name, errmsg);
      rv = false;
      continue;
    }
    m_chip.getValue(in.pin, in.bState);
    in.nextReport = std::chrono::steady_clock::now() +
                    std::chrono::microseconds(static_cast<int64_t>(in.reportInterval * 1e6));
    m_inputs.push_back(in);
    spdlog::info("[vscpl2drv-rpigpio] Input '{}' on GPIO {}: index {}, zone {}, subzone {}, {}.",
                 in.name,
                 in.pin,
                 in.index,
                 in.zone,
                 in.subzone,
                 in.bState ? "active" : "inactive");
  }

  // ---- Simulated links ----

  if (m_chip.isSimulated()) {
    for (const json &l : m_j_simLinks) {
      if (l.is_array() && (2 == l.size()) && l[0].is_number_integer() && l[1].is_number_integer()) {
        m_chip.simLink(l[0].get<unsigned>(), l[1].get<unsigned>());
      }
    }
    // Inputs take the level of their linked outputs now
    for (output_t &out : m_outputs) {
      m_chip.setValue(out.pin, out.bState);
    }
    std::vector<gpioEdge> edges;
    m_chip.waitEdges(0, edges);
    for (input_t &in : m_inputs) {
      m_chip.getValue(in.pin, in.bState);
    }
  }

  // ---- PWM ----

  for (const json &j : m_j_pwm) {
    if (!j.is_object() || !j.value("enable", true)) {
      continue;
    }
    pwm_t pwm;
    pwm.chip = "0";
    if (j.contains("chip")) {
      pwm.chip = j["chip"].is_string() ? j["chip"].get<std::string>() : std::to_string(j["chip"].get<int>());
    }
    pwm.channel    = static_cast<unsigned>(readNumber(j, "channel", 0));
    pwm.name       = j.value("name", "pwm" + pwm.chip + "." + std::to_string(pwm.channel));
    pwm.index      = static_cast<uint8_t>(m_pwms.size());
    pwm.zone       = m_zone;
    pwm.subzone    = m_subzone;
    pwm.bServo     = false;
    pwm.frequency  = 1000;
    pwm.level      = 0;
    pwm.servoMinUs = 1000;
    pwm.servoMaxUs = 2000;
    pwm.bOn        = j.value("on", true);
    readConfigByte(j, "index", pwm.index);
    readConfigByte(j, "zone", pwm.zone);
    readConfigByte(j, "subzone", pwm.subzone);
    std::string mode = j.value("mode", std::string("pwm"));
    vscp_makeLower(mode);
    pwm.bServo = ("servo" == mode);
    if (pwm.bServo) {
      pwm.frequency = 50;
    }
    readConfigValue(j, "frequency", pwm.frequency);
    readConfigValue(j, "level", pwm.level);
    readConfigValue(j, "servo-min-us", pwm.servoMinUs);
    readConfigValue(j, "servo-max-us", pwm.servoMaxUs);
    pwm.level   = std::clamp(pwm.level, 0.0, 100.0);
    pwm.evLevel = readEventDef(j.value("event-level", json()),
                               makeEventDef(VSCP_CLASS1_INFORMATION,
                                            VSCP_TYPE_INFORMATION_LEVEL_CHANGED,
                                            { EVDATA_VALUE, EVDATA_ZONE, EVDATA_SUBZONE }));

    if ((pwm.frequency <= 0) || (pwm.frequency > 50e6)) {
      spdlog::error("[vscpl2drv-rpigpio] PWM '{}': 'frequency' must be above 0. 1000 Hz used.", pwm.name);
      pwm.frequency = 1000;
    }

    pwm.ppwm = new CPwm();
    if (!pwm.ppwm->open(pwm.chip, pwm.channel, errmsg)) {
      spdlog::error("[vscpl2drv-rpigpio] PWM '{}': {}", pwm.name, errmsg);
      delete pwm.ppwm;
      rv = false;
      continue;
    }
    if (!applyPwm(pwm)) {
      spdlog::error("[vscpl2drv-rpigpio] PWM '{}': failed to set {}.", pwm.name, pwm.ppwm->getName());
    }
    m_pwms.push_back(pwm);
    spdlog::info("[vscpl2drv-rpigpio] PWM '{}' on {}: {}, {} Hz, level {}%, index {}, zone {}, subzone {}.",
                 pwm.name,
                 pwm.ppwm->getName(),
                 pwm.bServo ? "servo" : "pwm",
                 pwm.frequency,
                 pwm.level,
                 pwm.index,
                 pwm.zone,
                 pwm.subzone);
  }

  // ---- Decision matrix ----

  for (const json &j : m_j_dm) {
    if (!j.is_object() || !j.value("enable", true)) {
      continue;
    }
    dmrow_t row;
    row.vscp_class = readNumber(j, "class", -1);
    row.vscp_type  = readNumber(j, "type", -1);
    row.index      = readNumber(j, "index", -1);
    row.zone       = readNumber(j, "zone", -1);
    row.subzone    = readNumber(j, "subzone", -1);
    row.offset     = (row.vscp_class >= 512) && (row.vscp_class < 1024) ? 16 : 0;
    row.param      = 0;
    row.paramByte  = readNumber(j, "param-byte", -1);
    readConfigValue(j, "param", row.param);
    row.targets = readNames(j, "target");

    std::string action = j.value("action", std::string());
    vscp_makeLower(action);
    static const std::map<std::string, dmAction> actions = {
      { "on", dmAction::ON },           { "off", dmAction::OFF },          { "toggle", dmAction::TOGGLE },
      { "pulse", dmAction::PULSE },     { "status", dmAction::STATUS },    { "level", dmAction::LEVEL },
      { "frequency", dmAction::FREQUENCY }, { "pwm-on", dmAction::PWM_ON }, { "pwm-off", dmAction::PWM_OFF },
      { "report", dmAction::REPORT }
    };
    auto it = actions.find(action);
    if (actions.end() == it) {
      spdlog::error("[vscpl2drv-rpigpio] DM row with unknown action '{}': {}", action, j.dump());
      continue;
    }
    row.action = it->second;
    m_dm.push_back(row);
  }

  if (m_inputs.empty() && m_outputs.empty() && m_pwms.empty()) {
    spdlog::critical("[vscpl2drv-rpigpio] No inputs, outputs or PWM channels could be set up.");
    return false;
  }

  if (!rv) {
    spdlog::warn("[vscpl2drv-rpigpio] Some inputs, outputs or PWM channels could not be set up (see above).");
  }

  // Start waiting for edges
  m_bInputQuit = false;
  bool bEdges  = false;
  for (const input_t &in : m_inputs) {
    bEdges = bEdges || in.edges;
  }
  if (bEdges) {
    m_inputThread = std::thread(&CGpioDrv::inputThread, this);
  }

  return true;
}

///////////////////////////////////////////////////////////////////////////////
// closeIo
//

void
CGpioDrv::closeIo(void)
{
  m_bInputQuit = true;
  if (m_inputThread.joinable()) {
    m_inputThread.join();
  }

  for (output_t &out : m_outputs) {
    if (out.closeState >= 0) {
      m_chip.setValue(out.pin, 1 == out.closeState);
    }
  }
  for (pwm_t &pwm : m_pwms) {
    delete pwm.ppwm;
    pwm.ppwm = NULL;
  }

  m_inputs.clear();
  m_outputs.clear();
  m_pwms.clear();
  m_dm.clear();
  m_chip.close();
}

///////////////////////////////////////////////////////////////////////////////
// inputThread
//

void
CGpioDrv::inputThread(void)
{
  std::vector<gpioEdge> edges;
  while (!m_bInputQuit) {
    edges.clear();
    if (!m_chip.waitEdges(100, edges)) {
      spdlog::error("[vscpl2drv-rpigpio] Waiting for edges failed: {}", strerror(errno));
      std::this_thread::sleep_for(std::chrono::milliseconds(100));
      continue;
    }
    for (const gpioEdge &edge : edges) {
      handleEdge(edge);
    }
  }
}

///////////////////////////////////////////////////////////////////////////////
// handleEdge
//

void
CGpioDrv::handleEdge(const gpioEdge &edge)
{
  std::lock_guard<std::mutex> lock(m_ioMutex);
  for (input_t &in : m_inputs) {
    if (in.pin != edge.pin) {
      continue;
    }
    in.bState = edge.bRising;
    if (m_bDebug) {
      spdlog::debug("[vscpl2drv-rpigpio] Input '{}': {} edge.", in.name, edge.bRising ? "rising" : "falling");
    }
    sendEvent(edge.bRising ? in.evRising : in.evFalling,
              in.index,
              in.zone,
              in.subzone,
              edge.bRising ? 1 : 0,
              static_cast<uint32_t>(edge.timestamp / 1000));
  }
}

///////////////////////////////////////////////////////////////////////////////
// sendEvent
//

void
CGpioDrv::sendEvent(const evdef_t &ev, uint8_t index, uint8_t zone, uint8_t subzone, int value, uint32_t timestamp)
{
  if (!ev.bEnable) {
    return;
  }

  vscpEventEx ex;
  memset(&ex, 0, sizeof(ex));
  ex.head       = VSCP_PRIORITY_NORMAL;
  ex.vscp_class = ev.vscp_class;
  ex.vscp_type  = ev.vscp_type;
  if (16 == ev.guid.size()) {
    memcpy(ex.GUID, ev.guid.data(), 16);
  }
  else {
    memcpy(ex.GUID, m_guid.getGUID(), 16);
  }
  vscp_setEventExToNow(&ex);
  if (timestamp) {
    ex.timestamp = timestamp;
  }

  for (int b : ev.data) {
    if (ex.sizeData >= VSCP_LEVEL2_MAXDATA) {
      break;
    }
    switch (b) {
      case EVDATA_INDEX:
        ex.data[ex.sizeData++] = index;
        break;
      case EVDATA_ZONE:
        ex.data[ex.sizeData++] = zone;
        break;
      case EVDATA_SUBZONE:
        ex.data[ex.sizeData++] = subzone;
        break;
      case EVDATA_VALUE:
        ex.data[ex.sizeData++] = static_cast<uint8_t>(value);
        break;
      default:
        ex.data[ex.sizeData++] = static_cast<uint8_t>(b);
        break;
    }
  }

  if (VSCP_ERROR_SUCCESS != addEvent2ReceiveQueue(ex)) {
    spdlog::warn("[vscpl2drv-rpigpio] Event {},{} dropped (queue full).", ex.vscp_class, ex.vscp_type);
  }

  // The driver's own events also go through its decision matrix, so an input
  // can switch an output here. Not the events that DM actions cause: rows
  // could otherwise trigger each other without end.
  if (m_bDmOwnEvents && (0 == m_dmDepth) && !m_dm.empty()) {
    vscpEvent ev;
    memset(&ev, 0, sizeof(ev));
    ev.vscp_class = ex.vscp_class;
    ev.vscp_type  = ex.vscp_type;
    ev.sizeData   = ex.sizeData;
    ev.pdata      = ex.data;
    memcpy(ev.GUID, ex.GUID, 16);
    runDm(&ev);
  }
}

///////////////////////////////////////////////////////////////////////////////
// setOutput (m_ioMutex held)
//

void
CGpioDrv::setOutput(output_t &out, bool bState)
{
  out.bPulse = false;
  if (!m_chip.setValue(out.pin, bState)) {
    spdlog::error("[vscpl2drv-rpigpio] Failed to set output '{}' (GPIO {}).", out.name, out.pin);
    return;
  }
  out.bState = bState;
  if (m_bDebug) {
    spdlog::debug("[vscpl2drv-rpigpio] Output '{}' {}.", out.name, bState ? "on" : "off");
  }
  if (m_bReportState) {
    reportOutput(out);
  }
}

///////////////////////////////////////////////////////////////////////////////
// pulseOutput (m_ioMutex held)
//

void
CGpioDrv::pulseOutput(output_t &out, bool bOn, uint64_t ms, bool bReport)
{
  if (!m_chip.setValue(out.pin, bOn)) {
    spdlog::error("[vscpl2drv-rpigpio] Failed to set output '{}' (GPIO {}).", out.name, out.pin);
    return;
  }
  out.bState       = bOn;
  out.bPulse       = true;
  out.bPulseReport = bReport;
  out.pulseEnd     = std::chrono::steady_clock::now() + std::chrono::milliseconds(ms);
  if (bReport) {
    reportOutput(out);
  }
}

///////////////////////////////////////////////////////////////////////////////
// applyPwm
//

bool
CGpioDrv::applyPwm(pwm_t &pwm)
{
  if (NULL == pwm.ppwm) {
    return false;
  }
  if (!pwm.bOn) {
    return pwm.ppwm->enable(false);
  }
  uint64_t period = static_cast<uint64_t>(llround(1e9 / pwm.frequency));
  uint64_t duty;
  if (pwm.bServo) {
    double us = pwm.servoMinUs + (pwm.servoMaxUs - pwm.servoMinUs) * pwm.level / 100.0;
    duty      = static_cast<uint64_t>(llround(us * 1000));
  }
  else {
    duty = static_cast<uint64_t>(llround(period * pwm.level / 100.0));
  }
  return pwm.ppwm->set(period, duty);
}

///////////////////////////////////////////////////////////////////////////////
// setPwmLevel, setPwmFrequency, setPwmOn (m_ioMutex held)
//

void
CGpioDrv::setPwmLevel(pwm_t &pwm, double level)
{
  pwm.level = std::clamp(level, 0.0, 100.0);
  if (!applyPwm(pwm)) {
    spdlog::error("[vscpl2drv-rpigpio] Failed to set PWM '{}'.", pwm.name);
    return;
  }
  if (m_bReportState) {
    sendEvent(pwm.evLevel, pwm.index, pwm.zone, pwm.subzone, static_cast<int>(lround(pwm.level)));
  }
}

void
CGpioDrv::setPwmFrequency(pwm_t &pwm, double frequency)
{
  if ((frequency <= 0) || (frequency > 50e6)) {
    spdlog::error("[vscpl2drv-rpigpio] PWM '{}': frequency {} is out of range.", pwm.name, frequency);
    return;
  }
  pwm.frequency = frequency;
  if (!applyPwm(pwm)) {
    spdlog::error("[vscpl2drv-rpigpio] Failed to set PWM '{}'.", pwm.name);
  }
}

void
CGpioDrv::setPwmOn(pwm_t &pwm, bool bOn)
{
  pwm.bOn = bOn;
  if (!applyPwm(pwm)) {
    spdlog::error("[vscpl2drv-rpigpio] Failed to turn PWM '{}' {}.", pwm.name, bOn ? "on" : "off");
    return;
  }
  if (m_bReportState) {
    sendEvent(pwm.evLevel, pwm.index, pwm.zone, pwm.subzone, bOn ? static_cast<int>(lround(pwm.level)) : 0);
  }
}

///////////////////////////////////////////////////////////////////////////////
// reportInput, reportOutput (m_ioMutex held)
//

void
CGpioDrv::reportInput(input_t &in)
{
  bool bState = in.bState;
  if (m_chip.getValue(in.pin, bState)) {
    in.bState = bState;
  }
  sendEvent(in.bState ? in.evHigh : in.evLow, in.index, in.zone, in.subzone, in.bState ? 1 : 0);
}

void
CGpioDrv::reportOutput(output_t &out)
{
  sendEvent(out.bState ? out.evOn : out.evOff, out.index, out.zone, out.subzone, out.bState ? 1 : 0);
}

///////////////////////////////////////////////////////////////////////////////
// workerStarted
//

void
CGpioDrv::workerStarted(void)
{
  if (!m_bReportOnStart) {
    return;
  }
  std::lock_guard<std::mutex> lock(m_ioMutex);
  for (input_t &in : m_inputs) {
    reportInput(in);
  }
  for (output_t &out : m_outputs) {
    reportOutput(out);
  }
  for (pwm_t &pwm : m_pwms) {
    sendEvent(pwm.evLevel, pwm.index, pwm.zone, pwm.subzone, pwm.bOn ? static_cast<int>(lround(pwm.level)) : 0);
  }
}

///////////////////////////////////////////////////////////////////////////////
// poll
//
// Ends timed pulses and sends the periodic input reports
//

void
CGpioDrv::poll(void)
{
  auto now = std::chrono::steady_clock::now();
  std::lock_guard<std::mutex> lock(m_ioMutex);

  for (output_t &out : m_outputs) {
    if (out.bPulse && (now >= out.pulseEnd)) {
      out.bPulse = false;
      if (m_chip.setValue(out.pin, !out.bState)) {
        out.bState = !out.bState;
        if (out.bPulseReport) {
          reportOutput(out);
        }
      }
    }
  }

  for (input_t &in : m_inputs) {
    if ((in.reportInterval > 0) && (now >= in.nextReport)) {
      in.nextReport += std::chrono::microseconds(static_cast<int64_t>(in.reportInterval * 1e6));
      if (in.nextReport < now) {
        in.nextReport = now + std::chrono::microseconds(static_cast<int64_t>(in.reportInterval * 1e6));
      }
      reportInput(in);
    }
  }
}

// Does an event byte match a configured value (255 in the event = all)?
static bool
matchByte(const uint8_t *pdata, uint16_t size, int pos, int value)
{
  if (pos >= size) {
    return true; // Not given: all
  }
  return (255 == pdata[pos]) || (pdata[pos] == value);
}

// Time of a timed pulse event in ms (control byte and time, data bytes 3-7)
static uint64_t
pulseTimeMs(const uint8_t *pdata, uint16_t size)
{
  if (size < 8) {
    return 0;
  }
  uint64_t t = ((uint64_t) pdata[4] << 24) | ((uint64_t) pdata[5] << 16) | ((uint64_t) pdata[6] << 8) | pdata[7];
  switch (pdata[3] & 0x0F) {
    case 0:
      return (t + 999) / 1000; // us
    case 1:
      return t; // ms
    case 2:
      return t * 1000; // s
    case 3:
      return t * 60000; // min
    case 4:
      return t * 3600000; // h
    case 5:
      return t * 86400000; // days
    default:
      return 0;
  }
}

///////////////////////////////////////////////////////////////////////////////
// handleControl (m_ioMutex held)
//

bool
CGpioDrv::handleControl(uint16_t type, const uint8_t *pdata, uint16_t size)
{
  if ((0 == size) && (VSCP_TYPE_CONTROL_CHANGE_LEVEL != type)) {
    return false;
  }

  switch (type) {

    case VSCP_TYPE_CONTROL_TURNON:
    case VSCP_TYPE_CONTROL_TURNOFF:
    case VSCP_TYPE_CONTROL_TOGGLE_STATE:
      for (output_t &out : m_outputs) {
        if (matchByte(pdata, size, 0, out.index) && matchByte(pdata, size, 1, out.zone) &&
            matchByte(pdata, size, 2, out.subzone)) {
          bool bState = (VSCP_TYPE_CONTROL_TURNON == type)    ? true
                        : (VSCP_TYPE_CONTROL_TURNOFF == type) ? false
                                                              : !out.bState;
          setOutput(out, bState);
        }
      }
      return true;

    case VSCP_TYPE_CONTROL_TIMED_PULSE_ON:
    case VSCP_TYPE_CONTROL_TIMED_PULSE_OFF: {
      uint64_t ms = pulseTimeMs(pdata, size);
      if (0 == ms) {
        spdlog::warn("[vscpl2drv-rpigpio] Timed pulse without a valid time ignored.");
        return true;
      }
      bool bOn     = (VSCP_TYPE_CONTROL_TIMED_PULSE_ON == type);
      bool bReport = m_bReportState || (pdata[3] & 0xC0);
      for (output_t &out : m_outputs) {
        if (matchByte(pdata, size, 0, out.index) && matchByte(pdata, size, 1, out.zone) &&
            matchByte(pdata, size, 2, out.subzone)) {
          pulseOutput(out, bOn, ms, bReport);
        }
      }
      return true;
    }

    case VSCP_TYPE_CONTROL_SYNC:
      for (input_t &in : m_inputs) {
        if (matchByte(pdata, size, 0, in.index) && matchByte(pdata, size, 1, in.zone) &&
            matchByte(pdata, size, 2, in.subzone)) {
          reportInput(in);
        }
      }
      for (output_t &out : m_outputs) {
        if (matchByte(pdata, size, 0, out.index) && matchByte(pdata, size, 1, out.zone) &&
            matchByte(pdata, size, 2, out.subzone)) {
          reportOutput(out);
        }
      }
      return true;

    case VSCP_TYPE_CONTROL_CHANGE_LEVEL:
      // Byte 0 is the level (0-100), bytes 1 and 2 zone and subzone
      if (size < 1) {
        return true;
      }
      for (pwm_t &pwm : m_pwms) {
        if (matchByte(pdata, size, 1, pwm.zone) && matchByte(pdata, size, 2, pwm.subzone)) {
          setPwmLevel(pwm, pdata[0]);
        }
      }
      return true;
  }

  return false;
}

///////////////////////////////////////////////////////////////////////////////
// handleHostEvent
//

void
CGpioDrv::handleHostEvent(const vscpEvent *pEvent)
{
  std::lock_guard<std::mutex> lock(m_ioMutex);

  // Events that host events cause do not go through the DM again
  m_dmDepth++;
  if (m_bControlEvents) {
    if (VSCP_CLASS1_CONTROL == pEvent->vscp_class) {
      handleControl(pEvent->vscp_type, pEvent->pdata, pEvent->sizeData);
    }
    else if ((VSCP_CLASS2_LEVEL1_CONTROL == pEvent->vscp_class) && (pEvent->sizeData >= 16) &&
             (0 == memcmp(pEvent->pdata, m_guid.getGUID(), 16))) {
      handleControl(pEvent->vscp_type, pEvent->pdata + 16, pEvent->sizeData - 16);
    }
  }
  m_dmDepth--;

  runDm(pEvent);
}

///////////////////////////////////////////////////////////////////////////////
// runDm (m_ioMutex held)
//

void
CGpioDrv::runDm(const vscpEvent *pEvent)
{
  m_dmDepth++;
  for (const dmrow_t &row : m_dm) {
    if ((row.vscp_class >= 0) && (row.vscp_class != pEvent->vscp_class)) {
      continue;
    }
    if ((row.vscp_type >= 0) && (row.vscp_type != pEvent->vscp_type)) {
      continue;
    }
    const uint8_t *pdata = pEvent->pdata;
    int size             = pEvent->sizeData;
    int off              = row.offset;
    bool bMatch          = true;
    int crit[3]          = { row.index, row.zone, row.subzone };
    for (int i = 0; (i < 3) && bMatch; i++) {
      if (crit[i] < 0) {
        continue;
      }
      if ((off + i >= size) || ((255 != pdata[off + i]) && (pdata[off + i] != crit[i]))) {
        bMatch = false;
      }
    }
    if (bMatch) {
      doAction(row, pEvent);
    }
  }
  m_dmDepth--;
}

///////////////////////////////////////////////////////////////////////////////
// doAction (m_ioMutex held)
//

void
CGpioDrv::doAction(const dmrow_t &row, const vscpEvent *pEvent)
{
  double param = row.param;
  if (row.paramByte >= 0) {
    if (row.paramByte >= pEvent->sizeData) {
      spdlog::warn("[vscpl2drv-rpigpio] DM: the event has no data byte {} for the parameter.", row.paramByte);
      return;
    }
    param = pEvent->pdata[row.paramByte];
  }

  auto isTarget = [&row](const std::string &name) {
    for (const std::string &t : row.targets) {
      if (("*" == t) || (t == name)) {
        return true;
      }
    }
    return false;
  };

  if (m_bDebug) {
    spdlog::debug("[vscpl2drv-rpigpio] DM: action {} on {} targets.", static_cast<int>(row.action), row.targets.size());
  }

  switch (row.action) {
    case dmAction::ON:
    case dmAction::OFF:
    case dmAction::TOGGLE:
      for (output_t &out : m_outputs) {
        if (isTarget(out.name)) {
          setOutput(out,
                    (dmAction::ON == row.action)    ? true
                    : (dmAction::OFF == row.action) ? false
                                                    : !out.bState);
        }
      }
      break;

    case dmAction::PULSE:
      for (output_t &out : m_outputs) {
        if (isTarget(out.name)) {
          pulseOutput(out, true, static_cast<uint64_t>(param), m_bReportState);
        }
      }
      break;

    case dmAction::STATUS:
      for (input_t &in : m_inputs) {
        if (isTarget(in.name)) {
          reportInput(in);
        }
      }
      for (output_t &out : m_outputs) {
        if (isTarget(out.name)) {
          reportOutput(out);
        }
      }
      for (pwm_t &pwm : m_pwms) {
        if (isTarget(pwm.name)) {
          sendEvent(pwm.evLevel, pwm.index, pwm.zone, pwm.subzone, pwm.bOn ? static_cast<int>(lround(pwm.level)) : 0);
        }
      }
      break;

    case dmAction::LEVEL:
    case dmAction::FREQUENCY:
    case dmAction::PWM_ON:
    case dmAction::PWM_OFF:
      for (pwm_t &pwm : m_pwms) {
        if (!isTarget(pwm.name)) {
          continue;
        }
        if (dmAction::LEVEL == row.action) {
          setPwmLevel(pwm, param);
        }
        else if (dmAction::FREQUENCY == row.action) {
          setPwmFrequency(pwm, param);
        }
        else {
          setPwmOn(pwm, dmAction::PWM_ON == row.action);
        }
      }
      break;

    case dmAction::REPORT:
      for (input_t &in : m_inputs) {
        reportInput(in);
      }
      for (output_t &out : m_outputs) {
        reportOutput(out);
      }
      break;
  }
}

///////////////////////////////////////////////////////////////////////////////
//                           Worker thread
///////////////////////////////////////////////////////////////////////////////

//
// The worker thread takes the events from the host (control events and the
// decision matrix) and ends timed pulses and sends the periodic input
// reports (poll). The input thread (inputThread) waits for edges.
//

void *
workerThread(void *pData)
{
  CGpioDrv *pDrv = (CGpioDrv *) pData;
  if (NULL == pDrv) {
    spdlog::error("[vscpl2drv-rpigpio] workerThread: Invalid CGpioDrv pointer.");
    return NULL;
  }

  spdlog::info("[vscpl2drv-rpigpio] Worker thread started.");

  pDrv->workerStarted();

  while (!pDrv->m_bQuit) {

    //--------------------------------------------------------------------
    // Wait (max 100 ms) for an event from the host to send to the device
    //--------------------------------------------------------------------

    bool bEventAvailable = false;

    struct timespec ts;
    if (clock_gettime(CLOCK_REALTIME, &ts) == -1) {
      continue;
    }
    ts.tv_nsec += 10 * 1000000L; // 10 ms
    if (ts.tv_nsec >= 1000000000) {
      ts.tv_sec++;
      ts.tv_nsec -= 1000000000;
    }
    if (sem_timedwait(&pDrv->m_semSendQueue, &ts) == 0) {
      bEventAvailable = true;
    }

    if (bEventAvailable && !pDrv->m_bQuit) {

      // Get the event from the send queue
      vscpEvent *pEvent = NULL;
      pthread_mutex_lock(&pDrv->m_mutexSendQueue);
      if (!pDrv->m_sendQueue.empty()) {
        pEvent = pDrv->m_sendQueue.front();
        pDrv->m_sendQueue.pop_front();
      }
      pthread_mutex_unlock(&pDrv->m_mutexSendQueue);

      if (NULL == pEvent) {
        continue;
      }

      if (pDrv->m_bDebug) {
        std::string str;
        vscp_convertEventToString(str, pEvent);
        spdlog::debug("[vscpl2drv-rpigpio] Event from host: {}", str);
      }

      if (vscp_doLevel2Filter(pEvent, &pDrv->m_rxfilter)) {
        pDrv->handleHostEvent(pEvent);
      }
      vscp_deleteEvent_v2(&pEvent);
    }

    // Periodic work (readings, timers, polling)
    pDrv->poll();
  }

  spdlog::info("[vscpl2drv-rpigpio] Worker thread terminated.");

  return NULL;
}
