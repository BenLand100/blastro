/*
 * BLastro - Astronomical Image Processing Software
 * Copyright (C) 2026 Benjamin Land
 *
 * This program is free software: you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation, either version 3 of the License, or
 * (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with this program.  If not, see <https://www.gnu.org/licenses/>.
 */

#pragma once

#include "pcl/PCLBridge.h"
#include "pcl/PCLStubs.h"
#include "core/Logger.h"
#include <QDebug>
#include <QString>
#include <algorithm>
#include <cstring>
#include <pcl/api/APIInterface.h>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace blastro {

extern bool g_verbosePCL;

class PCLBridgeLogger {
public:
  PCLBridgeLogger(Logger::Level level, bool enabled = true)
      : m_level(level), m_enabled(enabled), m_dbg(&m_buffer) {
    m_dbg.noquote();
  }

  PCLBridgeLogger &operator()() { return *this; }

  template <typename T> PCLBridgeLogger &operator<<(const T &t) {
    if (m_enabled) {
      m_dbg << t;
    }
    return *this;
  }

  PCLBridgeLogger &operator<<(QDebug &(*f)(QDebug &)) {
    if (m_enabled) {
      m_dbg << f;
    }
    return *this;
  }

  PCLBridgeLogger &noquote() {
    if (m_enabled) {
      m_dbg.noquote();
    }
    return *this;
  }

  ~PCLBridgeLogger() {
    if (m_enabled && !m_buffer.isEmpty()) {
      QString msg = m_buffer.trimmed();
      if (msg.startsWith("[PCL Bridge]")) {
        msg = msg.mid(12).trimmed();
      } else if (msg.startsWith("[PCL Console]")) {
        msg = msg.mid(13).trimmed();
      } else if (msg.startsWith("[PCL Thread Console]")) {
        msg = msg.mid(20).trimmed();
      }
      Logger::log(m_level, "PCL Bridge", msg);
    }
  }

private:
  Logger::Level m_level;
  bool m_enabled;
  QString m_buffer;
  QDebug m_dbg;
};

struct PCLInterfaceInfo {
  QString id;
  meta_interface_handle hMeta = nullptr;
  pcl::interface_initialization_routine initFn = nullptr;
  pcl::interface_launch_routine launchFn = nullptr;
  pcl::interface_control_routine editPreferencesFn = nullptr;
  pcl::interface_process_import_routine importProcessFn = nullptr;
  pcl::global_notification_routine globalPrefUpdatedFn = nullptr;
  pcl::interface_process_validation_routine validateProcessFn = nullptr;
  pcl::interface_process_instantiation_routine newProcessFn = nullptr;
};

struct ParameterKey {
  meta_parameter_handle param;
  pcl::size_type rowIndex;

  bool operator==(const ParameterKey &o) const {
    return param == o.param && rowIndex == o.rowIndex;
  }
};

struct ParameterValue {
  std::vector<uint8_t> data;
  uint32 type = 0;
};

} // namespace blastro

namespace std {
template <> struct hash<blastro::ParameterKey> {
  size_t operator()(const blastro::ParameterKey &k) const {
    return hash<const void *>()(k.param) ^ hash<pcl::size_type>()(k.rowIndex);
  }
};
} // namespace std

namespace blastro {

extern std::unordered_map<meta_process_handle, PCLProcessInfo> g_processes;
extern std::unordered_map<std::string, meta_process_handle> g_processIdToHandle;
extern meta_process_handle g_currentDefiningProcess;
extern PCLModuleInfo *g_currentLoadingModule;

extern std::unordered_map<meta_interface_handle, PCLInterfaceInfo> g_interfaces;
extern std::unordered_map<std::string, meta_interface_handle> g_interfaceIdToHandle;
extern meta_interface_handle g_currentDefiningInterface;

extern std::unordered_map<std::string, control_handle> g_interfaceControls;
extern std::unordered_map<control_handle, api_handle> g_widgetToClient;

extern std::unordered_map<process_handle,
                          std::unordered_map<ParameterKey, ParameterValue>>
    g_processParameters;
extern std::unordered_map<meta_parameter_handle, std::string> g_paramHandleToId;
extern std::unordered_map<std::string, meta_parameter_handle> g_paramIdToHandle;
extern std::unordered_map<std::string, process_handle> g_interfaceActiveProcess;
extern PCLImageMock *g_activeImage;
extern PCLBridge *g_pclBridgeInstance;
extern QString g_activeExecutingProcessId;

struct ProcessExecutionGuard {
  ProcessExecutionGuard(const QString &processId) {
    g_activeExecutingProcessId = processId;
  }
  ~ProcessExecutionGuard() { g_activeExecutingProcessId.clear(); }
};

extern std::unordered_set<PCLImageMock *> g_heapImages;
extern std::unordered_map<image_handle, PCLImageMock *> g_attachedImages;

inline api_bool copyStringToChar16(const QString &str, char16_type *dst,
                                   size_type *len) {
  if (!len)
    return false;
  std::u16string str16 = str.toStdU16String();
  if (!dst) {
    *len = str16.length();
    return true;
  }
  size_type copyLen = std::min(*len, static_cast<size_type>(str16.length()));
  std::memcpy(dst, str16.c_str(), copyLen * sizeof(char16_type));
  dst[copyLen] = 0;
  *len = copyLen;
  return true;
}

// Shared memory allocation / lifecycle helpers implemented in PCLCoreMocks.cpp
void *pclMockAllocate(size_type size);
api_bool pclMockDeallocate(void *ptr);
void joinAndClearPCLThreads();

// Shared widget/interface helpers implemented in PCLWidgetMocks.cpp
void bindPendingPCLInterfaceRoutines(api_handle hInterface);
void firePCLInterfaceShowRoutine(api_handle hInterface);

// Stub override registration split by subsystem
void registerPCLCoreMockOverrides();
void registerPCLWidgetMockOverrides();

} // namespace blastro

#undef qDebug
#define qDebug                                                                 \
  ::blastro::PCLBridgeLogger(::blastro::Logger::Level::Info,                   \
                             ::blastro::g_verbosePCL)
#undef qInfo
#define qInfo ::blastro::PCLBridgeLogger(::blastro::Logger::Level::Info)
#undef qWarning
#define qWarning ::blastro::PCLBridgeLogger(::blastro::Logger::Level::Warning)
