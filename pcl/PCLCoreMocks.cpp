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


#include "pcl/PCLBridgeInternal.h"
#include "core/Preferences.h"
#include <QApplication>
#include <QDir>
#include <QFile>
#include <QProcess>
#include <QRegularExpression>
#include <QSettings>
#include <QThread>
#include <QTimer>
#include <QVariant>
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstring>
#include <iostream>
#include <mutex>
#include <optional>
#include <thread>

namespace blastro {

// ----------------------------------------------------------------------------
// PixelTraits LUT Mock
// ----------------------------------------------------------------------------
static api_pixtraits_lut s_lut;

// Undefine conflicting PCL macros to prevent clashes in our custom
// implementation
#undef uint8_to_uint16
#undef uint8_to_uint20
#undef uint8_to_uint24
#undef uint8_to_uint32
#undef uint16_to_uint8
#undef uint16_to_uint20
#undef uint16_to_uint24
#undef uint16_to_uint32
#undef uint20_to_uint8
#undef uint20_to_uint16
#undef uint20_to_uint32

static void initPixelTraitsLUT() {
  static bool initialized = false;
  if (initialized)
    return;

  constexpr double uint8_max_d = 255.0;
  constexpr double uint16_max_d = 65535.0;
  constexpr double uint20_max_d = 1048575.0; // (1 << 20) - 1

  constexpr double uint8_to_uint16 = uint16_max_d / uint8_max_d;
  constexpr double uint8_to_uint20 = uint20_max_d / uint8_max_d;
  constexpr double uint8_to_uint24 = 16777215.0 / uint8_max_d;
  constexpr double uint8_to_uint32 = 4294967295.0 / uint8_max_d;

  constexpr double uint16_to_uint8 = uint8_max_d / uint16_max_d;
  constexpr double uint16_to_uint20 = uint20_max_d / uint16_max_d;
  constexpr double uint16_to_uint24 = 16777215.0 / uint16_max_d;
  constexpr double uint16_to_uint32 = 4294967295.0 / uint16_max_d;

  constexpr double uint20_to_uint8 = uint8_max_d / uint20_max_d;
  constexpr double uint20_to_uint16 = uint16_max_d / uint20_max_d;
  constexpr double uint20_to_uint32 = 4294967295.0 / uint20_max_d;

  // 8-bit conversions
  for (uint32_t i = 0; i <= 255; ++i) {
    s_lut.pFLUT8[i] = (float)(i / uint8_max_d);
    s_lut.pFLUTA[i] = (float)(i / 65025.0);
    s_lut.p1FLUT8[i] = (float)(1.0 - i / uint8_max_d);
    s_lut.pDLUT8[i] = i / uint8_max_d;
    s_lut.pDLUTA[i] = i / 65025.0;
    s_lut.p1DLUT8[i] = 1.0 - i / uint8_max_d;
    s_lut.p16LUT8[i] = (uint16_t)(i * uint8_to_uint16);
    s_lut.p20LUT8[i] = (uint32_t)(i * uint8_to_uint20 + 0.5);
    s_lut.p24LUT8[i] = (uint32_t)(i * uint8_to_uint24 + 0.5);
    s_lut.p32LUT8[i] = (uint32_t)(i * uint8_to_uint32 + 0.5);
  }

  // 16-bit conversions
  for (uint32_t i = 0; i <= 65535; ++i) {
    s_lut.pFLUT16[i] = (float)(i / uint16_max_d);
    s_lut.pDLUT16[i] = i / uint16_max_d;
    s_lut.p8LUT16[i] = (uint8_t)(i * uint16_to_uint8 + 0.5);
    s_lut.p20LUT16[i] = (uint32_t)(i * uint16_to_uint20 + 0.5);
    s_lut.p24LUT16[i] = (uint32_t)(i * uint16_to_uint24 + 0.5);
    s_lut.p32LUT16[i] = (uint32_t)(i * uint16_to_uint32 + 0.5);
  }

  // 20-bit conversions (up to 1048575)
  for (uint32_t i = 0; i <= 1048575; ++i) {
    s_lut.pFLUT20[i] = (float)(i / uint20_max_d);
    s_lut.pDLUT20[i] = i / uint20_max_d;
    s_lut.p8LUT20[i] = (uint8_t)(i * uint20_to_uint8 + 0.5);
    s_lut.p16LUT20[i] = (uint16_t)(i * uint20_to_uint16 + 0.5);
    s_lut.p32LUT20[i] = (uint32_t)(i * uint20_to_uint32 + 0.5);
  }

  initialized = true;
}

// ----------------------------------------------------------------------------
// Mock API Implementations
// ----------------------------------------------------------------------------


static const api_pixtraits_lut *mock_GetPixelTraitsLUT(uint32 /*version*/) {
  initPixelTraitsLUT();
  return &s_lut;
}

static void mock_GetPixInsightVersion(uint32 *major, uint32 *minor,
                                      uint32 *release, uint32 *revision,
                                      uint32 *betaRelease,
                                      uint32 *confidentialRelease,
                                      uint32 *leVersion, char *langCode) {
  if (major)
    *major = 1;
  if (minor)
    *minor = 8;
  if (release)
    *release = 9;
  if (revision)
    *revision = 1;
  if (betaRelease)
    *betaRelease = 0;
  if (confidentialRelease)
    *confidentialRelease = 0;
  if (leVersion)
    *leVersion = 0;
  if (langCode)
    std::strcpy(langCode, "en");
}

static void *mock_Allocate(pcl::size_type size) { return std::malloc(size); }

static api_bool mock_Deallocate(void *ptr) {
  std::free(ptr);
  return true;
}

static console_handle mock_GetConsole() {
  return reinterpret_cast<console_handle>(1);
}

static api_bool mock_ValidateConsole(const_console_handle) { return true; }

static QString g_currentConsoleLine;
static int g_consoleCursorPos = 0;
static bool g_currentLineLogged = false;
static std::mutex g_consoleMutex;

static QString cleanConsoleTags(QString text) {
  // 1. Process conditional breaks <cbr> and <cbr/>
  int cbrIdx;
  while ((cbrIdx = text.indexOf("<cbr")) != -1) {
    int endTag = text.indexOf('>', cbrIdx);
    if (endTag == -1)
      break;
    int tagLen = endTag - cbrIdx + 1;
    text.replace(cbrIdx, tagLen, "\n");
  }

  // 2. Process standard breaks <br> and <br/>
  int brIdx;
  while ((brIdx = text.indexOf("<br")) != -1) {
    int endTag = text.indexOf('>', brIdx);
    if (endTag == -1)
      break;
    text.replace(brIdx, endTag - brIdx + 1, "\n");
  }

  // 3. Strip cosmetic/positioning tags
  static const QStringList tagsToStrip = {"<end>", "<beg>",  "<eol>",
                                          "<bol>", "<bwd>",  "<fwd>",
                                          "<up>",  "<down>", "<bsp>"};
  for (const auto &tag : tagsToStrip) {
    text.replace(tag, "");
  }

  // 4. Intercept progress bar tags like <* pbr 50 *>
  int startIdx = 0;
  while ((startIdx = text.indexOf("<*", startIdx)) != -1) {
    int endIdx = text.indexOf("*>", startIdx);
    if (endIdx == -1)
      break;

    QString tag = text.mid(startIdx + 2, endIdx - startIdx - 2).trimmed();
    if (tag.startsWith("pbr ") || tag.startsWith("pbr_")) {
      QString valStr = tag.mid(4).trimmed();
      if (valStr.endsWith('%'))
        valStr.chop(1);
      bool ok = false;
      double val = valStr.toDouble(&ok);
      if (ok) {
        int pct = 0;
        if (val <= 1.0 && val > 0.0) {
          pct = static_cast<int>(val * 100.0);
        } else {
          pct = static_cast<int>(val);
        }
        if (pct >= 0 && pct <= 100) {
          if (g_pclBridgeInstance) {
            emit g_pclBridgeInstance->progressUpdated(pct);
          }
        }
      }
    }
    text.remove(startIdx, endIdx - startIdx + 2);
  }
  return text;
}

static void writeConsoleBuffer(const QString &str, bool appendNewline) {
  std::lock_guard<std::mutex> lock(g_consoleMutex);

  QString cleanStr = cleanConsoleTags(str);
  bool lineStateChanged = false;

  QString channel = "PCL";
  if (!g_activeExecutingProcessId.isEmpty()) {
    channel = g_activeExecutingProcessId;
  } else if (g_pclBridgeInstance && g_pclBridgeInstance->moduleDescription() &&
             g_pclBridgeInstance->moduleDescription()->name) {
    channel = QString::fromUtf8(g_pclBridgeInstance->moduleDescription()->name);
  }

  for (int i = 0; i < cleanStr.length(); ++i) {
    QChar c = cleanStr[i];
    if (c == '\n') {
      // Finalize the current line
      if (g_currentLineLogged) {
        Logger::info(channel, "\r" + g_currentConsoleLine);
      } else if (!g_currentConsoleLine.isEmpty()) {
        Logger::info(channel, g_currentConsoleLine);
      }
      g_currentConsoleLine.clear();
      g_consoleCursorPos = 0;
      g_currentLineLogged = false;
      lineStateChanged = false;
    } else if (c == '\r') {
      g_consoleCursorPos = 0;
      lineStateChanged = true;
    } else if (c == '\b') {
      if (g_consoleCursorPos > 0) {
        g_consoleCursorPos--;
      }
      lineStateChanged = true;
    } else {
      // Overwrite or append
      if (g_consoleCursorPos < g_currentConsoleLine.length()) {
        g_currentConsoleLine[g_consoleCursorPos] = c;
      } else {
        while (g_currentConsoleLine.length() < g_consoleCursorPos) {
          g_currentConsoleLine.append(' ');
        }
        g_currentConsoleLine.append(c);
      }
      g_consoleCursorPos++;
      lineStateChanged = true;
    }
  }

  if (appendNewline) {
    if (g_currentLineLogged) {
      Logger::info(channel, "\r" + g_currentConsoleLine);
    } else if (!g_currentConsoleLine.isEmpty()) {
      Logger::info(channel, g_currentConsoleLine);
    }
    g_currentConsoleLine.clear();
    g_consoleCursorPos = 0;
    g_currentLineLogged = false;
  } else if (lineStateChanged && !g_currentConsoleLine.isEmpty()) {
    // Parse progress percentage from current state
    static QRegularExpression pctRe("(\\d+)%");
    auto match = pctRe.match(g_currentConsoleLine);
    if (match.hasMatch()) {
      bool ok = false;
      int pct = match.captured(1).toInt(&ok);
      if (ok && pct >= 0 && pct <= 100) {
        if (g_pclBridgeInstance) {
          emit g_pclBridgeInstance->progressUpdated(pct);
        }
      }
    }

    // Print/update in LogWindow
    if (g_currentLineLogged) {
      Logger::info(channel, "\r" + g_currentConsoleLine);
    } else {
      Logger::info(channel, g_currentConsoleLine);
      g_currentLineLogged = true;
    }
  }
}

static api_bool mock_WriteConsole(console_handle, const char16_type *text,
                                  api_bool appendNewline) {
  QString str = QString::fromUtf16(reinterpret_cast<const char16_t *>(text));
  writeConsoleBuffer(str, appendNewline);
  return true;
}

static api_bool mock_FlushConsole(console_handle) { return true; }

static api_bool mock_ShowConsole(console_handle, api_bool) { return true; }

static void mock_ProcessEvents(api_bool excludeUserInputEvents) {
  if (qApp && QThread::currentThread() == qApp->thread()) {
    qApp->processEvents(excludeUserInputEvents
                            ? QEventLoop::ExcludeUserInputEvents
                            : QEventLoop::AllEvents);
  }
}

static api_bool mock_GetParameterValue(const_process_handle hProcess,
                                       meta_parameter_handle hParam,
                                       pcl::size_type rowIndex, uint32 *parType,
                                       void *value, pcl::size_type *length) {
  auto procIt = g_processParameters.find(const_cast<process_handle>(hProcess));
  if (procIt == g_processParameters.end())
    return false;

  ParameterKey key{hParam, rowIndex};
  auto paramIt = procIt->second.find(key);
  if (paramIt == procIt->second.end())
    return false;

  const auto &val = paramIt->second;
  if (parType)
    *parType = val.type;

  if (value == nullptr) {
    if (length)
      *length = val.data.size();
    return true;
  }

  if (length) {
    pcl::size_type copyLen = std::min(*length, (pcl::size_type)val.data.size());
    std::memcpy(value, val.data.data(), copyLen);
    *length = copyLen;
  }
  return true;
}

static api_bool mock_SetParameterValue(process_handle hProcess,
                                       meta_parameter_handle hParam,
                                       pcl::size_type rowIndex,
                                       const void *value,
                                       pcl::size_type length) {
  ParameterKey key{hParam, rowIndex};
  ParameterValue val;
  const uint8_t *bytePtr = reinterpret_cast<const uint8_t *>(value);
  val.data.assign(bytePtr, bytePtr + length);
  val.type = 0;
  g_processParameters[hProcess][key] = val;
  return true;
}

static void mock_EnterModuleDefinitionContext() {}
static api_bool mock_IsModuleDefinitionContextActive() { return true; }
static void mock_ExitModuleDefinitionContext() {}

static void mock_EnterProcessDefinitionContext() {}
static api_bool mock_IsProcessDefinitionContextActive() { return true; }
static void mock_ExitProcessDefinitionContext() {}

static void mock_BeginProcessDefinition(meta_process_handle hMeta,
                                        const char *procId) {
  g_currentDefiningProcess = hMeta;
  PCLProcessInfo info;
  info.id = QString::fromUtf8(procId);
  info.hMeta = hMeta;
  g_processes[hMeta] = info;
  g_processIdToHandle[procId] = hMeta;
  qDebug() << "[PCL Bridge] Defining process:" << procId;
}

static void mock_SetProcessCategory(const char *cat) {
  qDebug() << "[PCL Bridge] Process category:" << cat;
}

static void mock_SetProcessCreationRoutine(pcl::process_creation_routine f) {
  if (g_currentDefiningProcess)
    g_processes[g_currentDefiningProcess].createFn = f;
}

static void
mock_SetProcessDestructionRoutine(pcl::process_destruction_routine f) {
  if (g_currentDefiningProcess)
    g_processes[g_currentDefiningProcess].destroyFn = f;
}

static void
mock_SetProcessInitializationRoutine(pcl::process_initialization_routine f) {
  if (g_currentDefiningProcess)
    g_processes[g_currentDefiningProcess].initFn = f;
}

static void mock_SetProcessExecutionRoutine(pcl::process_execution_routine f) {
  if (g_currentDefiningProcess)
    g_processes[g_currentDefiningProcess].executeFn = f;
}

static void
mock_SetProcessGlobalExecutionRoutine(pcl::process_global_execution_routine f) {
  if (g_currentDefiningProcess)
    g_processes[g_currentDefiningProcess].executeGlobalFn = f;
}

static pcl::process_default_interface_selection_routine
    g_defaultInterfaceSelection = nullptr;
static pcl::process_interface_selection_routine g_interfaceSelection = nullptr;

static void mock_SetProcessDefaultInterfaceSelectionRoutine(
    pcl::process_default_interface_selection_routine f) {
  g_defaultInterfaceSelection = f;
  qDebug() << "[PCL Bridge] Default interface selection routine registered.";
}

static void mock_SetProcessInterfaceSelectionRoutine(
    pcl::process_interface_selection_routine f) {
  g_interfaceSelection = f;
  qDebug() << "[PCL Bridge] Interface selection routine registered.";
}

static void mock_EndProcessDefinition() { g_currentDefiningProcess = nullptr; }

static bool isViewMock(const void *h) {
  if (!h)
    return false;
  const auto *v = reinterpret_cast<const PCLViewMock *>(h);
  return v->magic == 0x56494557;
}

static PCLImageMock *resolveImageMockMutable(image_handle h) {
  if (!h)
    return nullptr;

  // Check if it's an attached client handle
  auto it = g_attachedImages.find(h);
  if (it != g_attachedImages.end()) {
    return it->second;
  }

  // Check if it's a heap-allocated image mock
  auto *img = reinterpret_cast<PCLImageMock *>(h);
  if (g_heapImages.count(img)) {
    return img;
  }

  // Fallback to active image if the handle matches g_activeImage
  if (img == g_activeImage) {
    return g_activeImage;
  }

  return nullptr;
}

static const PCLImageMock *resolveImageMock(const_image_handle h) {
  return resolveImageMockMutable(const_cast<image_handle>(h));
}

static api_bool mock_GetImageGeometry(const_image_handle h, uint32 *w,
                                      uint32 *h_out, uint32 *n) {
  const auto *img = resolveImageMock(h);
  if (!img)
    return false;
  if (w)
    *w = img->width;
  if (h_out)
    *h_out = img->height;
  if (n)
    *n = img->numChannels;
  return true;
}

static api_bool mock_GetImageFormat(const_image_handle h, uint32 *nbits,
                                    api_bool *flt) {
  const auto *img = resolveImageMock(h);
  if (!img)
    return false;
  if (nbits)
    *nbits = img->bitsPerSample;
  if (flt)
    *flt = img->isFloat;
  return true;
}

static api_bool mock_GetImagePixelData(image_handle h, void ***data) {
  auto *img = resolveImageMockMutable(h);
  if (!img || !data)
    return false;
  img->updatePointers();
  *data = img->channelDataPointers.data();
  return true;
}

static api_bool mock_SetImagePixelData(image_handle, void **) { return true; }

static api_bool mock_SetImageGeometry(image_handle h, uint32 w, uint32 h_out,
                                      uint32 n) {
  qDebug() << "[PCL Bridge] mock_SetImageGeometry called: image =" << h
           << "w =" << w << "h =" << h_out << "n =" << n;
  auto *img = resolveImageMockMutable(h);
  if (img) {
    img->width = w;
    img->height = h_out;
    img->numChannels = n;
    if (img->wrappedBuffers.empty()) {
      img->ownedChannels.resize(n);
      for (uint32 i = 0; i < n; ++i) {
        img->ownedChannels[i].resize(w * h_out, 0.0f);
      }
    }
    img->updatePointers();
    return true;
  }
  return false;
}

static api_bool mock_SetImageColorSpace(image_handle h, uint32 cs) {
  qDebug() << "[PCL Bridge] mock_SetImageColorSpace called: image =" << h
           << "colorSpace =" << cs;
  auto *img = resolveImageMockMutable(h);
  if (img) {
    img->colorSpace = cs;
    return true;
  }
  return false;
}

static image_handle mock_GetViewImage(view_handle hView) {
  if (!hView)
    return nullptr;
  auto *view = reinterpret_cast<PCLViewMock *>(hView);
  return view->hImage;
}

static window_handle mock_GetViewParentWindow(const_view_handle hView) {
  qDebug() << "[PCL Bridge] mock_GetViewParentWindow called: view =" << hView;
  if (!hView)
    return nullptr;
  auto *view = reinterpret_cast<const PCLViewMock *>(hView);
  return const_cast<PCLWindowMock *>(view->parentWindow);
}

static view_handle mock_GetImageWindowMainView(const_window_handle hWindow) {
  qDebug() << "[PCL Bridge] mock_GetImageWindowMainView called: window ="
           << hWindow;
  if (!hWindow)
    return nullptr;
  auto *window = reinterpret_cast<const PCLWindowMock *>(hWindow);
  return window->mainView;
}

static view_handle mock_GetImageWindowCurrentView(const_window_handle hWindow) {
  qDebug() << "[PCL Bridge] mock_GetImageWindowCurrentView called: window ="
           << hWindow;
  if (!hWindow)
    return nullptr;
  auto *window = reinterpret_cast<const PCLWindowMock *>(hWindow);
  return window->mainView;
}

static api_bool mock_GetViewScreenTransferFunctions(const_view_handle hView,
                                                    double *m, double *c0,
                                                    double *c1, double *r0,
                                                    double *r1) {
  qDebug() << "[PCL Bridge] mock_GetViewScreenTransferFunctions called: view ="
           << hView;

  // Compute per-channel STF parameters from the actual image data.
  // PixInsight autostretch: c0 = max(0, median - 2.8*MAD), midtone m places
  // background at targetBkg. We compute statistics for channels 0..N-1 and set
  // channel 3 as the average (luminance joint channel).

  const double targetBkg = 0.25; // PixInsight default target background level
  const double kMAD = 2.8;       // Shadow clipping factor

  int nChan = g_activeImage ? (int)g_activeImage->numChannels : 3;

  // Autostretch: midtone balance is solved analytically below — no MTF lambda
  // needed.

  // Initialize all 4 channels to neutral defaults
  for (int i = 0; i < 4; ++i) {
    if (m)
      m[i] = 0.5;
    if (c0)
      c0[i] = 0.0;
    if (c1)
      c1[i] = 1.0;
    if (r0)
      r0[i] = 0.0;
    if (r1)
      r1[i] = 1.0;
  }

  if (!g_activeImage)
    return true;

  double sumM[3] = {0, 0, 0};
  double sumC0[3] = {0, 0, 0};
  int validChans = 0;

  for (int c = 0; c < nChan && c < 3; ++c) {
    const float *data = nullptr;
    int N = g_activeImage->width * g_activeImage->height;
    if (!g_activeImage->wrappedBuffers.empty() &&
        c < (int)g_activeImage->wrappedBuffers.size()) {
      data = g_activeImage->wrappedBuffers[c]->data();
    } else if (c < (int)g_activeImage->ownedChannels.size()) {
      data = g_activeImage->ownedChannels[c].data();
    }
    if (!data || N == 0)
      continue;

    // Compute mean and a robust MAD approximation using sampled pixels
    int sampleStep = std::max(1, N / 10000);
    double sum = 0;
    int count = 0;
    for (int p = 0; p < N; p += sampleStep) {
      sum += data[p];
      ++count;
    }
    double mean = count > 0 ? sum / count : 0.0;

    // Approximate MAD as mean absolute deviation from mean (fast, no sort
    // needed)
    double madSum = 0;
    for (int p = 0; p < N; p += sampleStep) {
      madSum += std::abs(data[p] - mean);
    }
    double mad = count > 0 ? madSum / count : 0.01;

    // Compute shadow clipping
    double shadows = std::max(0.0, mean - kMAD * mad);
    double clippedMean = (mean - shadows) / (1.0 - shadows);

    // Midtone balance: find m such that MTF(clippedMean, m) = targetBkg
    // Solving: targetBkg*(2*m-1)*x - targetBkg*m = (m-1)*x
    // => m = (targetBkg*x - x) / (targetBkg*2*x - targetBkg - x) ...
    // algebraically: m = (x - targetBkg*x) / (x - 2*targetBkg*x + targetBkg)
    //   = x*(1-targetBkg) / (x*(1-2*targetBkg) + targetBkg)
    double midtone = 0.5;
    if (clippedMean > 0.0 && clippedMean < 1.0) {
      double x = clippedMean;
      double d = x * (1.0 - 2.0 * targetBkg) + targetBkg;
      if (std::abs(d) > 1e-10)
        midtone = std::max(0.001, std::min(0.999, x * (1.0 - targetBkg) / d));
    }

    if (m)
      m[c] = midtone;
    if (c0)
      c0[c] = shadows;
    if (c1)
      c1[c] = 1.0;
    if (r0)
      r0[c] = 0.0;
    if (r1)
      r1[c] = 1.0;

    sumM[c] = midtone;
    sumC0[c] = shadows;
    ++validChans;

    qDebug() << "[PCL Bridge] STF ch" << c << ": mean=" << mean << "mad=" << mad
             << "shadows=" << shadows << "midtone=" << midtone;
  }

  // Channel 3: joint luminance — average of R/G/B
  if (validChans > 0) {
    double avgM = 0, avgC0 = 0;
    for (int c = 0; c < validChans; ++c) {
      avgM += sumM[c];
      avgC0 += sumC0[c];
    }
    avgM /= validChans;
    avgC0 /= validChans;
    if (m)
      m[3] = avgM;
    if (c0)
      c0[3] = avgC0;
    if (c1)
      c1[3] = 1.0;
    if (r0)
      r0[3] = 0.0;
    if (r1)
      r1[3] = 1.0;
  }

  return true;
}

static api_bool mock_GetViewScreenTransferFunctionsEnabled(view_handle hView) {
  qDebug() << "[PCL Bridge] mock_GetViewScreenTransferFunctionsEnabled called: "
              "view ="
           << hView;
  return true; // STF always enabled — DeepSNR needs it to calibrate noise model
}

static api_bool mock_GetImageColorSpace(const_image_handle h, uint32 *cs) {
  if (!h)
    return false;
  auto *img = reinterpret_cast<const PCLImageMock *>(h);
  if (cs)
    *cs = img->colorSpace;
  return true;
}

static api_bool mock_LockView(const_view_handle hView) {
  qDebug() << "[PCL Bridge] mock_LockView called: view =" << hView;
  return true;
}

static api_bool mock_UnlockView(const_view_handle hView) {
  qDebug() << "[PCL Bridge] mock_UnlockView called: view =" << hView;
  return true;
}

static image_handle mock_CreateImage(uint32 w, uint32 h, uint32 n, uint32 nbits,
                                     api_bool flt, uint32 cs, void *) {
  qDebug() << "[PCL Bridge] mock_CreateImage called: w =" << w << "h =" << h
           << "n =" << n;
  auto *img = new PCLImageMock();
  img->width = w;
  img->height = h;
  img->numChannels = n;
  img->bitsPerSample = nbits;
  img->isFloat = flt;
  img->colorSpace = cs;
  img->ownedChannels.resize(n);
  for (uint32 i = 0; i < n; ++i) {
    img->ownedChannels[i].resize(w * h, 0.0f);
  }
  img->updatePointers();
  g_heapImages.insert(img);
  return reinterpret_cast<image_handle>(img);
}

static api_bool mock_AttachToImage(image_handle hImage, const_view_handle hView,
                                   api_bool readOnly) {
  qDebug() << "[PCL Bridge] mock_AttachToImage called: image =" << hImage
           << "view =" << hView << "readOnly =" << readOnly;
  if (!hImage) {
    qWarning() << "[PCL Bridge] mock_AttachToImage: null image handle passed!";
    return false;
  }

  PCLImageMock *source = nullptr;
  if (hView) {
    if (isViewMock(hView)) {
      auto *view = reinterpret_cast<const PCLViewMock *>(hView);
      source = view->hImage;
    } else {
      auto *srcImg =
          reinterpret_cast<PCLImageMock *>(const_cast<void *>(hView));
      if (g_heapImages.count(srcImg) || srcImg == g_activeImage) {
        source = srcImg;
      }
    }
  }
  if (!source) {
    source = g_activeImage;
  }

  if (!source) {
    qWarning()
        << "[PCL Bridge] mock_AttachToImage: failed to find source image mock!";
    return false;
  }

  auto *target = resolveImageMockMutable(hImage);
  if (target) {
    target->width = source->width;
    target->height = source->height;
    target->numChannels = source->numChannels;
    target->bitsPerSample = source->bitsPerSample;
    target->isFloat = source->isFloat;
    target->colorSpace = source->colorSpace;
    target->wrappedBuffers = source->wrappedBuffers;
    target->ownedChannels = source->ownedChannels;
    target->updatePointers();
    qDebug() << "[PCL Bridge] mock_AttachToImage: successfully copied source "
                "image to target mock";
  }

  g_attachedImages[hImage] = source;
  qDebug() << "[PCL Bridge] mock_AttachToImage: mapped client handle" << hImage
           << "to source mock" << source;

  return true;
}

static api_bool mock_GetImageRGBWS(const_image_handle hImage,
                                   api_RGBWS *rgbws) {
  qDebug() << "[PCL Bridge] mock_GetImageRGBWS called: image =" << hImage
           << "rgbws =" << rgbws;
  if (!rgbws)
    return false;

  rgbws->gamma = 2.2f;
  rgbws->isSRGBGamma = true;

  // Default sRGB chromaticity coordinates (Rx, Gx, Bx) and (Ry, Gy, By)
  rgbws->x[0] = 0.64f;
  rgbws->y[0] = 0.33f;
  rgbws->x[1] = 0.30f;
  rgbws->y[1] = 0.60f;
  rgbws->x[2] = 0.15f;
  rgbws->y[2] = 0.06f;

  // Default sRGB luminance coefficients
  rgbws->Y[0] = 0.212639f;
  rgbws->Y[1] = 0.715168f;
  rgbws->Y[2] = 0.072193f;

  return true;
}

static api_bool mock_DetachFromImage(image_handle hImage) {
  qDebug() << "[PCL Bridge] mock_DetachFromImage called: image =" << hImage;
  g_attachedImages.erase(hImage);
  auto *img = reinterpret_cast<PCLImageMock *>(hImage);
  if (img && g_heapImages.count(img)) {
    g_heapImages.erase(img);
    delete img;
  }
  return true;
}

static bool g_abortEnabled = false;
static bool g_abortRequested = false;

static api_bool mock_Abort() {
  qDebug() << "[PCL Bridge] mock_Abort called";
  g_abortRequested = true;
  return true;
}

static api_bool mock_DisableAbort() {
  qDebug() << "[PCL Bridge] mock_DisableAbort called";
  g_abortEnabled = false;
  return true;
}

static api_bool mock_EnableAbort() {
  qDebug() << "[PCL Bridge] mock_EnableAbort called";
  g_abortEnabled = true;
  return true;
}

static uint32 mock_GetProcessStatus() {
  uint32 status = 0;
  if (g_abortEnabled)
    status |= 0x40000000;
  if (g_abortRequested)
    status |= 0x80000000;
  return status;
}

static void fillPropertyValue(api_property_value *value,
                              const std::string &id) {
  if (!value)
    return;
  std::memset(value, 0, sizeof(api_property_value));

  int numChannels = g_activeImage ? g_activeImage->numChannels : 3;

  if (id == "MAD") {
    static std::vector<double> s_mad(16, 0.01);
    value->type = 0x0000000000280000; // VTYPE_DVECTOR
    value->dimX = numChannels;
    value->data.blockValue = s_mad.data();
  } else if (id == "Median") {
    static std::vector<double> s_median(16, 0.1);
    value->type = 0x0000000000280000; // VTYPE_DVECTOR
    value->dimX = numChannels;
    value->data.blockValue = s_median.data();
  } else if (id == "Mean") {
    static std::vector<double> s_mean(16, 0.1);
    value->type = 0x0000000000280000; // VTYPE_DVECTOR
    value->dimX = numChannels;
    value->data.blockValue = s_mean.data();
  } else {
    value->type = 0; // VTYPE_INVALID
  }
}

static api_bool mock_GetViewPropertyExists(api_handle /*hModule*/,
                                           const_view_handle hView,
                                           const char *id, uint64 *type) {
  qDebug() << "[PCL Bridge] mock_GetViewPropertyExists called: view =" << hView
           << "id =" << id;
  std::string propId = id ? id : "";
  if (type) {
    if (propId == "MAD" || propId == "Median" || propId == "Mean") {
      *type = 0x0000000000280000; // VTYPE_DVECTOR
    } else {
      *type = 0; // VTYPE_INVALID
    }
  }
  return true;
}

static api_bool mock_ComputeViewProperty(api_handle /*hModule*/, view_handle hView,
                                         const char *id, api_bool /*notify*/,
                                         api_property_value *value) {
  qDebug() << "[PCL Bridge] mock_ComputeViewProperty called: view =" << hView
           << "id =" << id;
  std::string propId = id ? id : "";
  fillPropertyValue(value, propId);
  return true;
}

static api_bool mock_GetViewPropertyValue(api_handle /*hModule*/,
                                          const_view_handle hView,
                                          const char *id,
                                          api_property_value *value) {
  qDebug() << "[PCL Bridge] mock_GetViewPropertyValue called: view =" << hView
           << "id =" << id;
  std::string propId = id ? id : "";
  fillPropertyValue(value, propId);
  return true;
}

static api_bool mock_SetViewPropertyValue(api_handle /*hModule*/, view_handle hView,
                                          const char *id,
                                          const api_property_value * /*value*/,
                                          uint32 /*flags*/, api_bool /*notify*/) {
  qDebug() << "[PCL Bridge] mock_SetViewPropertyValue called: view =" << hView
           << "id =" << id;
  return true;
}

// ----------------------------------------------------------------------------
// Mock Module & Interface lifecycle routines
// ----------------------------------------------------------------------------

static void mock_SetModuleOnLoadRoutine(pcl::module_on_load_routine f) {
  if (g_currentLoadingModule) {
    g_currentLoadingModule->onLoadFn = f;
  }
  qDebug() << "[PCL Bridge] Module OnLoad routine registered.";
}

static void mock_SetModuleOnUnloadRoutine(pcl::module_on_unload_routine f) {
  if (g_currentLoadingModule) {
    g_currentLoadingModule->onUnloadFn = f;
  }
  qDebug() << "[PCL Bridge] Module OnUnload routine registered.";
}

static void mock_BeginInterfaceDefinition(meta_interface_handle hMeta,
                                          const char *ifaceId, uint32 /*flags*/) {
  g_currentDefiningInterface = hMeta;
  PCLInterfaceInfo info;
  info.id = QString::fromUtf8(ifaceId);
  info.hMeta = hMeta;
  g_interfaces[hMeta] = info;
  g_interfaceIdToHandle[ifaceId] = hMeta;
  qDebug() << "[PCL Bridge] Defining interface:" << ifaceId;
}

static void mock_SetInterfaceInitializationRoutine(
    pcl::interface_initialization_routine f) {
  if (g_currentDefiningInterface) {
    g_interfaces[g_currentDefiningInterface].initFn = f;
    qDebug() << "[PCL Bridge] Interface initialization routine set for:"
             << g_interfaces[g_currentDefiningInterface].id;
  }
}

static void mock_SetInterfaceLaunchRoutine(pcl::interface_launch_routine f) {
  if (g_currentDefiningInterface) {
    g_interfaces[g_currentDefiningInterface].launchFn = f;
    qDebug() << "[PCL Bridge] Interface launch routine set for:"
             << g_interfaces[g_currentDefiningInterface].id;
  }
}

static void
mock_SetInterfaceEditPreferencesRoutine(pcl::interface_control_routine f) {
  if (g_currentDefiningInterface) {
    g_interfaces[g_currentDefiningInterface].editPreferencesFn = f;
    qDebug() << "[PCL Bridge] Interface edit preferences routine set for:"
             << g_interfaces[g_currentDefiningInterface].id;
  }
}

static void
mock_SetInterfaceProcessImportRoutine(pcl::interface_process_import_routine f) {
  if (g_currentDefiningInterface) {
    g_interfaces[g_currentDefiningInterface].importProcessFn = f;
    qDebug() << "[PCL Bridge] Interface process import routine set for:"
             << g_interfaces[g_currentDefiningInterface].id;
  }
}

static void mock_SetGlobalPreferencesUpdatedNotificationRoutine(
    pcl::global_notification_routine f) {
  if (g_currentDefiningInterface) {
    g_interfaces[g_currentDefiningInterface].globalPrefUpdatedFn = f;
    qDebug() << "[PCL Bridge] Global preferences updated notification routine "
                "set for:"
             << g_interfaces[g_currentDefiningInterface].id;
  }
}

static void mock_SetInterfaceProcessValidationRoutine(
    pcl::interface_process_validation_routine f) {
  if (g_currentDefiningInterface) {
    g_interfaces[g_currentDefiningInterface].validateProcessFn = f;
    qDebug() << "[PCL Bridge] Interface process validation routine set for:"
             << g_interfaces[g_currentDefiningInterface].id;
  }
}

static void mock_SetProcessInterfaceValidationRoutine(
    pcl::process_interface_validation_routine f) {
  if (g_currentDefiningProcess) {
    g_processes[g_currentDefiningProcess].validateInterfaceFn = f;
    qDebug() << "[PCL Bridge] Process interface validation routine set for:"
             << g_processes[g_currentDefiningProcess].id;
  }
}

static void mock_SetProcessSetServerHandleRoutine(pcl::process_set_handle_routine f) {
  if (g_currentDefiningProcess) {
    g_processes[g_currentDefiningProcess].setServerHandleFn = f;
    qDebug() << "[PCL Bridge] Process set server handle routine set for:"
             << g_processes[g_currentDefiningProcess].id;
  }
}

static void mock_SetInterfaceProcessInstantiationRoutine(pcl::interface_process_instantiation_routine f) {
  if (g_currentDefiningInterface) {
    g_interfaces[g_currentDefiningInterface].newProcessFn = f;
    qDebug() << "[PCL Bridge] Interface process instantiation routine set for:"
             << g_interfaces[g_currentDefiningInterface].id;
  }
}

static void mock_SetProcessClonationRoutine(pcl::process_clonation_routine f) {
  if (g_currentDefiningProcess) {
    g_processes[g_currentDefiningProcess].cloneFn = f;
    qDebug() << "[PCL Bridge] Process clonation routine set for:"
             << g_processes[g_currentDefiningProcess].id;
  }
}

static void mock_SetProcessAssignmentRoutine(pcl::process_assignment_routine f) {
  if (g_currentDefiningProcess) {
    g_processes[g_currentDefiningProcess].assignFn = f;
    qDebug() << "[PCL Bridge] Process assignment routine set for:"
             << g_processes[g_currentDefiningProcess].id;
  }
}

static process_handle mock_CreateProcessInstance(api_handle /*hModule*/, meta_process_handle hMeta) {
  if (!hMeta) return nullptr;
  const auto &procInfo = g_processes[hMeta];
  process_handle hProc = nullptr;
  if (procInfo.createFn) {
    hProc = procInfo.createFn(hMeta);
    if (hProc && procInfo.setServerHandleFn) {
      procInfo.setServerHandleFn(hProc, hProc);
    }
    if (hProc && procInfo.initFn) {
      procInfo.initFn(hProc);
    }
  }
  qDebug() << "[PCL Bridge] CreateProcessInstance:" << procInfo.id << "->" << hProc;
  return hProc;
}

static process_handle mock_CloneProcessInstance(api_handle /*hModule*/, const_process_handle hSrc, uint32 /*flags*/) {
  if (!hSrc) return nullptr;
  for (const auto &pair : g_processes) {
    const auto &procInfo = pair.second;
    if (procInfo.cloneFn) {
      process_handle hCloned = procInfo.cloneFn(hSrc);
      if (hCloned && procInfo.setServerHandleFn) {
        procInfo.setServerHandleFn(hCloned, hCloned);
      }
      qDebug() << "[PCL Bridge] CloneProcessInstance ->" << hCloned;
      return hCloned;
    }
  }
  return nullptr;
}

static api_bool mock_AssignProcessInstance(process_handle hDst, const_process_handle hSrc, uint32 /*flags*/) {
  if (!hDst || !hSrc) return false;
  for (const auto &pair : g_processes) {
    const auto &procInfo = pair.second;
    if (procInfo.assignFn) {
      return procInfo.assignFn(hDst, hSrc);
    }
  }
  return false;
}

static void mock_EndInterfaceDefinition() {
  g_currentDefiningInterface = nullptr;
}


struct PCLThreadMock {
  api_handle client = nullptr;
  pcl::thread_exec_routine execFn = nullptr;
  std::atomic<bool> active{false};
  std::atomic<uint32> status{0};
  std::thread worker;
};

static std::mutex g_threadsMutex;
static std::unordered_map<api_handle, PCLThreadMock *> g_threads;
static thread_local thread_handle g_currentThread = nullptr;

static thread_handle mock_CreateThread(api_handle hModule, api_handle client,
                                       uint32 flags) {
  Q_UNUSED(hModule);
  Q_UNUSED(flags);
  qDebug() << "[PCL Bridge] mock_CreateThread called: client =" << client;
  auto *thread = new PCLThreadMock();
  thread->client = client;
  {
    std::lock_guard<std::mutex> lock(g_threadsMutex);
    g_threads[client] = thread;
  }
  return client;
}

static api_bool mock_SetThreadExecRoutine(thread_handle hThread,
                                          pcl::thread_exec_routine execFn) {
  qDebug() << "[PCL Bridge] mock_SetThreadExecRoutine called: thread ="
           << hThread;
  std::lock_guard<std::mutex> lock(g_threadsMutex);
  auto it = g_threads.find(hThread);
  if (it != g_threads.end()) {
    it->second->execFn = execFn;
    return true;
  }
  return false;
}

static void mock_StartThread(thread_handle hThread, uint32 priority) {
  qDebug() << "[PCL Bridge] mock_StartThread called: thread =" << hThread
           << "priority =" << priority;
  PCLThreadMock *thread = nullptr;
  pcl::thread_exec_routine execFn = nullptr;
  {
    std::lock_guard<std::mutex> lock(g_threadsMutex);
    auto it = g_threads.find(hThread);
    if (it != g_threads.end()) {
      thread = it->second;
      if (thread) {
        execFn = thread->execFn;
      }
    }
  }
  if (thread && execFn) {
    if (thread->worker.joinable()) {
      thread->worker.join();
    }
    thread->active.store(true);
    qDebug() << "[PCL Bridge] Spawning background thread asynchronously...";
    thread->worker = std::thread([hThread, thread, execFn]() {
      g_currentThread = hThread;
      try {
        execFn(hThread);
      } catch (...) {
        qWarning() << "[PCL Bridge] Exception in background thread";
      }
      thread->active.store(false);
      qDebug() << "[PCL Bridge] Background thread completed.";
    });
  }
}

static api_bool mock_IsThreadActive(const_thread_handle hThread) {
  std::lock_guard<std::mutex> lock(g_threadsMutex);
  auto it = g_threads.find(const_cast<thread_handle>(hThread));
  if (it != g_threads.end() && it->second) {
    return it->second->active.load();
  }
  return false;
}

static api_bool mock_WaitThread(thread_handle hThread, uint32 msec) {
  qDebug() << "[PCL Bridge] mock_WaitThread called: thread =" << hThread
           << "msec =" << msec;
  PCLThreadMock *thread = nullptr;
  {
    std::lock_guard<std::mutex> lock(g_threadsMutex);
    auto it = g_threads.find(hThread);
    if (it != g_threads.end()) {
      thread = it->second;
    }
  }
  if (thread) {
    if (msec == 0xFFFFFFFF) {
      if (thread->worker.joinable() &&
          thread->worker.get_id() != std::this_thread::get_id()) {
        thread->worker.join();
      } else {
        while (thread->active.load()) {
          std::this_thread::sleep_for(std::chrono::milliseconds(5));
        }
      }
    } else {
      uint32 elapsed = 0;
      while (thread->active.load() && elapsed < msec) {
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
        elapsed += 5;
      }
    }
  }
  return true;
}

static void mock_SleepThread(thread_handle hThread, uint32 msec) {
  qDebug() << "[PCL Bridge] mock_SleepThread called: thread =" << hThread
           << "msec =" << msec;
  std::this_thread::sleep_for(std::chrono::milliseconds(msec));
}

static uint32 mock_GetThreadStatus(const_thread_handle hThread) {
  std::lock_guard<std::mutex> lock(g_threadsMutex);
  auto it = g_threads.find(const_cast<thread_handle>(hThread));
  if (it != g_threads.end() && it->second) {
    return it->second->status.load();
  }
  return 0;
}

static void mock_SetThreadStatus(thread_handle hThread, uint32 status) {
  std::lock_guard<std::mutex> lock(g_threadsMutex);
  auto it = g_threads.find(hThread);
  if (it != g_threads.end() && it->second) {
    it->second->status.store(status);
  }
}

static void mock_KillThread(thread_handle hThread) {
  qDebug() << "[PCL Bridge] mock_KillThread called: thread =" << hThread;
  std::lock_guard<std::mutex> lock(g_threadsMutex);
  auto it = g_threads.find(hThread);
  if (it != g_threads.end() && it->second) {
    it->second->active.store(false);
  }
}

static thread_handle mock_GetCurrentThread() { return g_currentThread; }

static void mock_AppendThreadConsoleOutputText(thread_handle,
                                               const char16_type *text,
                                               api_bool appendNewline) {
  QString str = QString::fromUtf16(reinterpret_cast<const char16_t *>(text));
  writeConsoleBuffer(str, appendNewline);
}


static api_bool mock_GetViewId(const_view_handle hView, char *id,
                               pcl::size_type *length) {
  if (!hView)
    return false;
  const auto *view = reinterpret_cast<const PCLViewMock *>(hView);
  std::string str = view->id.toStdString();
  qDebug() << "[PCL Bridge] GetViewId/FullId: view =" << view
           << "id =" << view->id;
  if (!length)
    return false;
  if (!id) {
    *length = str.length();
    return true;
  }
  pcl::size_type copyLen = std::min(*length, (pcl::size_type)str.length());
  std::memcpy(id, str.c_str(), copyLen);
  id[copyLen] = 0;
  *length = copyLen;
  return true;
}

static void mock_GetViewLocks(const_view_handle hView, api_bool *readLocked,
                              api_bool *writeLocked) {
  qDebug() << "[PCL Bridge] mock_GetViewLocks called: view =" << hView;
  if (readLocked)
    *readLocked = true;
  if (writeLocked)
    *writeLocked = true;
}



static ::QSettings &getBLastroSettings() {
  static ::QSettings settings("BLastro", "BLastro");
  return settings;
}

static api_bool mock_ReadSettingsString(api_handle /*hModule*/, char16_type **value,
                                        const char *key, api_bool /*global*/) {
  if (!key || !value)
    return false;
  QString qkey = QString::fromUtf8(key);

  QVariant val = getBLastroSettings().value(qkey);
  qDebug() << "[PCL Settings] ReadSettingsString:" << qkey << "->" << val;
  if (val.isValid()) {
    QString str = val.toString();
    int len = str.length();
    char16_type *buf = reinterpret_cast<char16_type *>(
        mock_Allocate((len + 1) * sizeof(char16_type)));
    if (!buf)
      return false;
    std::memcpy(buf, str.utf16(), len * sizeof(char16_type));
    buf[len] = 0;
    *value = buf;
    return true;
  }
  return false;
}

static api_bool mock_WriteSettingsString(api_handle /*hModule*/,
                                         const char16_type *value,
                                         const char *key, api_bool /*global*/) {
  if (!key)
    return false;
  QString qkey = QString::fromUtf8(key);
  QString val =
      value ? QString::fromUtf16(reinterpret_cast<const char16_t *>(value))
            : QString();
  qDebug() << "[PCL Settings] WriteSettingsString:" << qkey << "<-" << val;
  getBLastroSettings().setValue(qkey, val);
  return true;
}

static api_bool mock_ReadSettingsFlag(api_handle /*hModule*/, api_bool *value,
                                      const char *key, api_bool /*global*/) {
  if (!key || !value)
    return false;
  QString qkey = QString::fromUtf8(key);
  QVariant val = getBLastroSettings().value(qkey);
  qDebug() << "[PCL Settings] ReadSettingsFlag:" << qkey << "->" << val;
  if (val.isValid()) {
    *value = val.toBool();
    return true;
  }
  return false;
}

static api_bool mock_WriteSettingsFlag(api_handle /*hModule*/, api_bool value,
                                       const char *key, api_bool /*global*/) {
  if (!key)
    return false;
  QString qkey = QString::fromUtf8(key);
  qDebug() << "[PCL Settings] WriteSettingsFlag:" << qkey << "<-"
           << (bool)value;
  getBLastroSettings().setValue(qkey, (bool)value);
  return true;
}

static api_bool mock_ReadSettingsReal(api_handle /*hModule*/, double *value,
                                      const char *key, api_bool /*global*/) {
  if (!key || !value)
    return false;
  QString qkey = QString::fromUtf8(key);
  QVariant val = getBLastroSettings().value(qkey);
  qDebug() << "[PCL Settings] ReadSettingsReal:" << qkey << "->" << val;
  if (val.isValid()) {
    *value = val.toDouble();
    return true;
  }
  return false;
}

static api_bool mock_WriteSettingsReal(api_handle /*hModule*/, double value,
                                       const char *key, api_bool /*global*/) {
  if (!key)
    return false;
  QString qkey = QString::fromUtf8(key);
  qDebug() << "[PCL Settings] WriteSettingsReal:" << qkey << "<-" << value;
  getBLastroSettings().setValue(qkey, value);
  return true;
}

static api_bool mock_ReadSettingsInteger(api_handle /*hModule*/, int32 *value,
                                         const char *key, api_bool /*global*/) {
  if (!key || !value)
    return false;
  QString qkey = QString::fromUtf8(key);
  QVariant val = getBLastroSettings().value(qkey);
  qDebug() << "[PCL Settings] ReadSettingsInteger:" << qkey << "->" << val;
  if (val.isValid()) {
    *value = val.toInt();
    return true;
  }
  return false;
}

static api_bool mock_WriteSettingsInteger(api_handle /*hModule*/, int32 value,
                                          const char *key, api_bool /*global*/) {
  if (!key)
    return false;
  QString qkey = QString::fromUtf8(key);
  qDebug() << "[PCL Settings] WriteSettingsInteger:" << qkey << "<-" << value;
  getBLastroSettings().setValue(qkey, value);
  return true;
}

static api_bool mock_ReadSettingsUnsignedInteger(api_handle /*hModule*/,
                                                 uint32 *value, const char *key,
                                                 api_bool /*global*/) {
  if (!key || !value)
    return false;
  QString qkey = QString::fromUtf8(key);
  QVariant val = getBLastroSettings().value(qkey);
  qDebug() << "[PCL Settings] ReadSettingsUnsignedInteger:" << qkey << "->"
           << val;
  if (val.isValid()) {
    *value = val.toUInt();
    return true;
  }
  return false;
}

static api_bool mock_WriteSettingsUnsignedInteger(api_handle /*hModule*/,
                                                  uint32 value, const char *key,
                                                  api_bool /*global*/) {
  if (!key)
    return false;
  QString qkey = QString::fromUtf8(key);
  qDebug() << "[PCL Settings] WriteSettingsUnsignedInteger:" << qkey << "<-"
           << value;
  getBLastroSettings().setValue(qkey, value);
  return true;
}

static api_bool mock_GetGlobalString(const char *globalKey, char16_type *value,
                                     pcl::size_type *maxLen) {
  if (!globalKey || !maxLen)
    return false;
  QString key = QString::fromUtf8(globalKey);
  // Suppress spammy license checks from logs
  if (!key.contains("License")) {
    qDebug() << "[PCL Global] GetGlobalString:" << key;
  }
  QString result = "";
  if (key.contains("License", Qt::CaseInsensitive)) {
    result = "BLastro-Community-License";
  } else if (key == "Application/LibraryDirectory") {
    result = "/opt/PixInsight/library";
  } else if (key == "Application/BaseDirectory") {
    result = "/opt/PixInsight";
  }

  if (result.isEmpty())
    return false;

  // Length query
  if (!value) {
    *maxLen = result.length() + 1;
    return true;
  }

  // Actual string fetch
  if (*maxLen > 0) {
    int len = qMin(static_cast<int>(*maxLen) - 1, result.length());
    std::memcpy(value, result.utf16(), len * sizeof(char16_type));
    value[len] = 0;
    *maxLen = len;
    return true;
  }
  return false;
}

static api_bool mock_GetGlobalInteger(const char *globalKey, void *value,
                                      api_bool isSigned) {
  if (!globalKey || !value)
    return false;
  QString key = QString::fromUtf8(globalKey);
  qDebug() << "[PCL Global] GetGlobalInteger:" << key
           << "isSigned =" << (bool)isSigned;

  int val = 0;
  if (key == "Workspace/PrimaryScreenCenterX") {
    val = 960;
  } else if (key == "Workspace/PrimaryScreenCenterY") {
    val = 540;
  }

  if (isSigned) {
    *reinterpret_cast<int32 *>(value) = val;
  } else {
    *reinterpret_cast<uint32 *>(value) = val;
  }
  return true;
}

static api_bool mock_GetGlobalFlag(const char *globalKey, api_bool *value) {
  if (!globalKey)
    return false;
  QString key = QString::fromUtf8(globalKey);
  qDebug() << "[PCL Global] GetGlobalFlag:" << key;

  bool val = false;
  bool found = false;

  if (key == "Application/ParallelProcessing" ||
      key == "Application/UseParallelProcessing") {
    val = true;
    found = true;
  } else if (key == "Application/UseGPU") {
    val = false;
    found = true;
  } else if (key == "Application/UseAVX" || key == "Application/UseAVX2" ||
             key == "Application/UseAVX512") {
    val = true;
    found = true;
  }

  if (found) {
    if (value) {
      *value = val;
    }
    return true;
  }
  return false;
}

static api_bool mock_GetGlobalReal(const char *globalKey, double *value) {
  if (!globalKey || !value)
    return false;
  QString key = QString::fromUtf8(globalKey);
  qDebug() << "[PCL Global] GetGlobalReal:" << key;

  double val = 0.0;
  bool found = false;

  if (key == "Workspace/PrimaryScreenDPI") {
    val = 96.0;
    found = true;
  } else if (key == "Workspace/PrimaryScreenPixelRatio" ||
             key == "Workspace/DisplayPixelRatio") {
    val = 1.0;
    found = true;
  }

  if (found) {
    *value = val;
    return true;
  }
  return false;
}

static void mock_SetRealTimePreviewGenerationStartNotificationRoutine(
    pcl::global_notification_routine) {
  qDebug()
      << "[PCL Bridge] "
         "mock_SetRealTimePreviewGenerationStartNotificationRoutine called";
}

static void mock_SetRealTimePreviewGenerationFinishNotificationRoutine(
    pcl::global_notification_routine) {
  qDebug()
      << "[PCL Bridge] "
         "mock_SetRealTimePreviewGenerationFinishNotificationRoutine called";
}

static void mock_ExitInterfaceDefinitionContext() {
  qDebug() << "[PCL Bridge] mock_ExitInterfaceDefinitionContext called";
}

// ============================================================================
// Process / Parameter Metadata Definition Mocks
// ============================================================================
static void mock_BeginParameterDefinition(meta_parameter_handle hParam,
                                          const char *paramId, uint32 type) {
  if (hParam && paramId) {
    g_paramHandleToId[hParam] = paramId;
    g_paramIdToHandle[paramId] = hParam;
  }
  qDebug() << "[PCL ProcessDef] BeginParameterDefinition:" << paramId
           << "type =" << type;
}

static void mock_SetParameterProcessVersionRange(uint32 minVer, uint32 maxVer) {
  qDebug() << "[PCL ProcessDef] SetParameterProcessVersionRange:" << minVer
           << "to" << maxVer;
}

static void mock_SetParameterRequired(api_bool required) {
  qDebug() << "[PCL ProcessDef] SetParameterRequired:" << (bool)required;
}

static void mock_SetParameterReadOnly(api_bool readOnly) {
  qDebug() << "[PCL ProcessDef] SetParameterReadOnly:" << (bool)readOnly;
}

static void mock_SetParameterLockRoutine(void *routine) {
  qDebug() << "[PCL ProcessDef] SetParameterLockRoutine:" << routine;
}

static void mock_SetParameterAllocationRoutine(void *routine) {
  qDebug() << "[PCL ProcessDef] SetParameterAllocationRoutine:" << routine;
}

static void mock_SetParameterLengthQueryRoutine(void *routine) {
  qDebug() << "[PCL ProcessDef] SetParameterLengthQueryRoutine:" << routine;
}

static void mock_SetDefaultBooleanValue(api_bool value) {
  qDebug() << "[PCL ProcessDef] SetDefaultBooleanValue:" << (bool)value;
}

static void mock_SetDefaultNumericValue(double value) {
  qDebug() << "[PCL ProcessDef] SetDefaultNumericValue:" << value;
}

static void mock_SetValidNumericRange(double minVal, double maxVal) {
  qDebug() << "[PCL ProcessDef] SetValidNumericRange:" << minVal << "to"
           << maxVal;
}

static void mock_SetPrecision(int32 precision) {
  qDebug() << "[PCL ProcessDef] SetPrecision:" << precision;
}

static void mock_SetScientificNotation(api_bool scientific) {
  qDebug() << "[PCL ProcessDef] SetScientificNotation:" << (bool)scientific;
}

static void mock_EndParameterDefinition() {
  qDebug() << "[PCL ProcessDef] EndParameterDefinition";
}


static void
mock_SetProcessEditPreferencesRoutine(pcl::process_edit_preferences_routine f) {
  if (g_currentDefiningProcess) {
    g_processes[g_currentDefiningProcess].editPreferencesFn = f;
    g_processes[g_currentDefiningProcess].hasEditPreferences = (f != nullptr);
    qDebug() << "[PCL Bridge] Process edit preferences routine set for:"
             << g_processes[g_currentDefiningProcess].id
             << "hasEditPreferences ="
             << g_processes[g_currentDefiningProcess].hasEditPreferences;
  }
}

static api_bool mock_EditProcessPreferences(meta_process_handle hMetaProcess) {
  qDebug()
      << "[PCL Bridge] mock_EditProcessPreferences called for meta-process:"
      << hMetaProcess;
  if (hMetaProcess) {
    auto it = g_processes.find(hMetaProcess);
    if (it != g_processes.end() && it->second.editPreferencesFn) {
      qDebug() << "[PCL Bridge] Invoking process edit preferences routine...";
      api_bool ok = it->second.editPreferencesFn(hMetaProcess);
      qDebug() << "[PCL Bridge] Process edit preferences routine returned:"
               << ok;
      return ok;
    }
  }
  return false;
}

static void mock_SetProcessClassInitializationRoutine(
    pcl::process_class_initialization_routine f) {
  if (g_currentDefiningProcess) {
    g_processes[g_currentDefiningProcess].classInitFn = f;
    qDebug() << "[PCL Bridge] Process class initialization routine set for:"
             << g_processes[g_currentDefiningProcess].id;
  }
}

static void mock_SetProcessExecutionPreferencesRoutine(
    pcl::process_execution_preferences_routine f) {
  if (g_currentDefiningProcess) {
    g_processes[g_currentDefiningProcess].executionPreferencesFn = f;
    qDebug() << "[PCL Bridge] Process execution preferences routine set for:"
             << g_processes[g_currentDefiningProcess].id;
  }
}


struct PCLTimer {
  QTimer *qtimer = nullptr;
  api_handle receiver = nullptr;
  pcl::timer_event_routine callback = nullptr;
  timer_handle self = nullptr;

  PCLTimer() {
    qtimer = new QTimer();
    self = reinterpret_cast<timer_handle>(this);
    // Lambda captures `this` so the callback can be fired without Q_OBJECT/MOC
    QObject::connect(qtimer, &QTimer::timeout, [this]() {
      if (callback)
        callback(self, reinterpret_cast<control_handle>(receiver));
    });
  }

  ~PCLTimer() {
    qtimer->stop();
    delete qtimer;
    qtimer = nullptr;
  }
};

static timer_handle mock_CreateTimer(api_handle /*hModule*/,
                                     api_handle /*client*/, uint32 /*flags*/) {
  PCLTimer *t = new PCLTimer();
  qDebug() << "[PCL Bridge] CreateTimer ->" << reinterpret_cast<void *>(t);
  return reinterpret_cast<timer_handle>(t);
}

static void mock_GetTimerInterval(const_timer_handle h, uint32 *msec) {
  if (!h || !msec)
    return;
  const PCLTimer *t = reinterpret_cast<const PCLTimer *>(h);
  *msec = static_cast<uint32>(t->qtimer->interval());
}

static void mock_SetTimerInterval(timer_handle h, uint32 msec) {
  if (!h)
    return;
  PCLTimer *t = reinterpret_cast<PCLTimer *>(h);
  qDebug() << "[PCL Bridge] SetTimerInterval" << msec << "ms";
  t->qtimer->setInterval(static_cast<int>(msec));
}

static api_bool mock_GetTimerSingleShot(const_timer_handle h) {
  if (!h)
    return false;
  const PCLTimer *t = reinterpret_cast<const PCLTimer *>(h);
  return t->qtimer->isSingleShot();
}

static void mock_SetTimerSingleShot(timer_handle h, api_bool singleShot) {
  if (!h)
    return;
  PCLTimer *t = reinterpret_cast<PCLTimer *>(h);
  qDebug() << "[PCL Bridge] SetTimerSingleShot" << (bool)singleShot;
  t->qtimer->setSingleShot(singleShot);
}

static api_bool mock_IsTimerActive(const_timer_handle h) {
  if (!h)
    return false;
  const PCLTimer *t = reinterpret_cast<const PCLTimer *>(h);
  return t->qtimer->isActive();
}

static api_bool mock_StartTimer(timer_handle h) {
  if (!h)
    return false;
  PCLTimer *t = reinterpret_cast<PCLTimer *>(h);
  qDebug() << "[PCL Bridge] StartTimer interval =" << t->qtimer->interval()
           << "ms";
  t->qtimer->start();
  return true;
}

static void mock_StopTimer(timer_handle h) {
  if (!h)
    return;
  PCLTimer *t = reinterpret_cast<PCLTimer *>(h);
  qDebug() << "[PCL Bridge] StopTimer";
  t->qtimer->stop();
}

static api_bool
mock_SetTimerNotifyEventRoutine(timer_handle h, api_handle receiver,
                                pcl::timer_event_routine routine) {
  if (!h)
    return false;
  PCLTimer *t = reinterpret_cast<PCLTimer *>(h);
  t->receiver = receiver;
  t->callback = routine;
  qDebug() << "[PCL Bridge] SetTimerNotifyEventRoutine receiver =" << receiver
           << "routine =" << (bool)routine;
  return true;
}



void *pclMockAllocate(size_type size) {
  return mock_Allocate(size);
}

api_bool pclMockDeallocate(void *ptr) {
  return mock_Deallocate(ptr);
}

void joinAndClearPCLThreads() {
  std::vector<PCLThreadMock *> threadsToJoin;
  {
    std::lock_guard<std::mutex> lock(g_threadsMutex);
    threadsToJoin.reserve(g_threads.size());
    for (auto &pair : g_threads) {
      if (pair.second) {
        threadsToJoin.push_back(pair.second);
      }
    }
    g_threads.clear();
  }
  for (auto *t : threadsToJoin) {
    if (t->worker.joinable() &&
        t->worker.get_id() != std::this_thread::get_id()) {
      t->worker.join();
    }
    delete t;
  }
  g_currentThread = nullptr;
}

void registerPCLCoreMockOverrides() {
  overridePCLStub("Global/GetPixelTraitsLUT",
                  reinterpret_cast<void *>(mock_GetPixelTraitsLUT));
  overridePCLStub("Global/GetPixInsightVersion",
                  reinterpret_cast<void *>(mock_GetPixInsightVersion));
  overridePCLStub("Global/Allocate", reinterpret_cast<void *>(mock_Allocate));
  overridePCLStub("Global/Deallocate",
                  reinterpret_cast<void *>(mock_Deallocate));
  overridePCLStub("Global/GetConsole",
                  reinterpret_cast<void *>(mock_GetConsole));
  overridePCLStub("Global/ValidateConsole",
                  reinterpret_cast<void *>(mock_ValidateConsole));
  overridePCLStub("Global/WriteConsole",
                  reinterpret_cast<void *>(mock_WriteConsole));
  overridePCLStub("Global/FlushConsole",
                  reinterpret_cast<void *>(mock_FlushConsole));
  overridePCLStub("Global/ShowConsole",
                  reinterpret_cast<void *>(mock_ShowConsole));
  overridePCLStub("Global/ProcessEvents",
                  reinterpret_cast<void *>(mock_ProcessEvents));
  overridePCLStub("Global/Abort", reinterpret_cast<void *>(mock_Abort));
  overridePCLStub("Global/DisableAbort",
                  reinterpret_cast<void *>(mock_DisableAbort));
  overridePCLStub("Global/EnableAbort",
                  reinterpret_cast<void *>(mock_EnableAbort));
  overridePCLStub("Process/GetParameterValue",
                  reinterpret_cast<void *>(mock_GetParameterValue));
  overridePCLStub("Process/SetParameterValue",
                  reinterpret_cast<void *>(mock_SetParameterValue));
  overridePCLStub("ModuleDefinition/EnterModuleDefinitionContext",
                  reinterpret_cast<void *>(mock_EnterModuleDefinitionContext));
  overridePCLStub(
      "ModuleDefinition/IsModuleDefinitionContextActive",
      reinterpret_cast<void *>(mock_IsModuleDefinitionContextActive));
  overridePCLStub("ModuleDefinition/ExitModuleDefinitionContext",
                  reinterpret_cast<void *>(mock_ExitModuleDefinitionContext));
  overridePCLStub("ModuleDefinition/SetModuleOnLoadRoutine",
                  reinterpret_cast<void *>(mock_SetModuleOnLoadRoutine));
  overridePCLStub("ModuleDefinition/SetModuleOnUnloadRoutine",
                  reinterpret_cast<void *>(mock_SetModuleOnUnloadRoutine));
  overridePCLStub("ProcessDefinition/EnterProcessDefinitionContext",
                  reinterpret_cast<void *>(mock_EnterProcessDefinitionContext));
  overridePCLStub(
      "ProcessDefinition/IsProcessDefinitionContextActive",
      reinterpret_cast<void *>(mock_IsProcessDefinitionContextActive));
  overridePCLStub("ProcessDefinition/BeginProcessDefinition",
                  reinterpret_cast<void *>(mock_BeginProcessDefinition));
  overridePCLStub("ProcessDefinition/SetProcessCategory",
                  reinterpret_cast<void *>(mock_SetProcessCategory));
  overridePCLStub("ProcessDefinition/SetProcessCreationRoutine",
                  reinterpret_cast<void *>(mock_SetProcessCreationRoutine));
  overridePCLStub("ProcessDefinition/SetProcessDestructionRoutine",
                  reinterpret_cast<void *>(mock_SetProcessDestructionRoutine));
  overridePCLStub(
      "ProcessDefinition/SetProcessInitializationRoutine",
      reinterpret_cast<void *>(mock_SetProcessInitializationRoutine));
  overridePCLStub("ProcessDefinition/SetProcessExecutionRoutine",
                  reinterpret_cast<void *>(mock_SetProcessExecutionRoutine));
  overridePCLStub(
      "ProcessDefinition/SetProcessGlobalExecutionRoutine",
      reinterpret_cast<void *>(mock_SetProcessGlobalExecutionRoutine));
  overridePCLStub(
      "ProcessDefinition/SetProcessDefaultInterfaceSelectionRoutine",
      reinterpret_cast<void *>(
          mock_SetProcessDefaultInterfaceSelectionRoutine));
  overridePCLStub(
      "ProcessDefinition/SetProcessInterfaceSelectionRoutine",
      reinterpret_cast<void *>(mock_SetProcessInterfaceSelectionRoutine));
  overridePCLStub("ProcessDefinition/EndProcessDefinition",
                  reinterpret_cast<void *>(mock_EndProcessDefinition));
  overridePCLStub("ProcessDefinition/ExitProcessDefinitionContext",
                  reinterpret_cast<void *>(mock_ExitProcessDefinitionContext));
  overridePCLStub("InterfaceDefinition/BeginInterfaceDefinition",
                  reinterpret_cast<void *>(mock_BeginInterfaceDefinition));
  overridePCLStub(
      "InterfaceDefinition/SetInterfaceInitializationRoutine",
      reinterpret_cast<void *>(mock_SetInterfaceInitializationRoutine));
  overridePCLStub("InterfaceDefinition/SetInterfaceLaunchRoutine",
                  reinterpret_cast<void *>(mock_SetInterfaceLaunchRoutine));
  overridePCLStub("InterfaceDefinition/EndInterfaceDefinition",
                  reinterpret_cast<void *>(mock_EndInterfaceDefinition));
  overridePCLStub("Thread/CreateThread",
                  reinterpret_cast<void *>(mock_CreateThread));
  overridePCLStub("Thread/StartThread",
                  reinterpret_cast<void *>(mock_StartThread));
  overridePCLStub("Thread/KillThread",
                  reinterpret_cast<void *>(mock_KillThread));
  overridePCLStub("Thread/IsThreadActive",
                  reinterpret_cast<void *>(mock_IsThreadActive));
  overridePCLStub("Thread/WaitThread",
                  reinterpret_cast<void *>(mock_WaitThread));
  overridePCLStub("Thread/SleepThread",
                  reinterpret_cast<void *>(mock_SleepThread));
  overridePCLStub("Thread/GetThreadStatus",
                  reinterpret_cast<void *>(mock_GetThreadStatus));
  overridePCLStub("Thread/SetThreadStatus",
                  reinterpret_cast<void *>(mock_SetThreadStatus));
  overridePCLStub("Thread/GetCurrentThread",
                  reinterpret_cast<void *>(mock_GetCurrentThread));
  overridePCLStub("Thread/SetThreadExecRoutine",
                  reinterpret_cast<void *>(mock_SetThreadExecRoutine));
  overridePCLStub("Thread/AppendThreadConsoleOutputText",
                  reinterpret_cast<void *>(mock_AppendThreadConsoleOutputText));
  overridePCLStub("SharedImage/CreateImage",
                  reinterpret_cast<void *>(mock_CreateImage));
  overridePCLStub("SharedImage/GetImageGeometry",
                  reinterpret_cast<void *>(mock_GetImageGeometry));
  overridePCLStub("SharedImage/GetImageFormat",
                  reinterpret_cast<void *>(mock_GetImageFormat));
  overridePCLStub("SharedImage/GetImagePixelData",
                  reinterpret_cast<void *>(mock_GetImagePixelData));
  overridePCLStub("SharedImage/SetImagePixelData",
                  reinterpret_cast<void *>(mock_SetImagePixelData));
  overridePCLStub("SharedImage/SetImageGeometry",
                  reinterpret_cast<void *>(mock_SetImageGeometry));
  overridePCLStub("SharedImage/SetImageColorSpace",
                  reinterpret_cast<void *>(mock_SetImageColorSpace));
  overridePCLStub("SharedImage/GetImageColorSpace",
                  reinterpret_cast<void *>(mock_GetImageColorSpace));
  overridePCLStub("SharedImage/AttachToImage",
                  reinterpret_cast<void *>(mock_AttachToImage));
  overridePCLStub("SharedImage/GetImageRGBWS",
                  reinterpret_cast<void *>(mock_GetImageRGBWS));
  overridePCLStub("SharedImage/DetachFromImage",
                  reinterpret_cast<void *>(mock_DetachFromImage));
  overridePCLStub("View/GetViewImage",
                  reinterpret_cast<void *>(mock_GetViewImage));
  overridePCLStub("View/GetViewId", reinterpret_cast<void *>(mock_GetViewId));
  overridePCLStub("View/GetViewFullId",
                  reinterpret_cast<void *>(mock_GetViewId));
  overridePCLStub("View/GetViewLocks",
                  reinterpret_cast<void *>(mock_GetViewLocks));
  overridePCLStub("View/LockView", reinterpret_cast<void *>(mock_LockView));
  overridePCLStub("View/UnlockView", reinterpret_cast<void *>(mock_UnlockView));
  overridePCLStub(
      "View/GetViewScreenTransferFunctions",
      reinterpret_cast<void *>(mock_GetViewScreenTransferFunctions));
  overridePCLStub(
      "View/GetViewScreenTransferFunctionsEnabled",
      reinterpret_cast<void *>(mock_GetViewScreenTransferFunctionsEnabled));
  overridePCLStub("View/GetViewPropertyExists",
                  reinterpret_cast<void *>(mock_GetViewPropertyExists));
  overridePCLStub("View/ComputeViewProperty",
                  reinterpret_cast<void *>(mock_ComputeViewProperty));
  overridePCLStub("View/GetViewPropertyValue",
                  reinterpret_cast<void *>(mock_GetViewPropertyValue));
  overridePCLStub("View/SetViewPropertyValue",
                  reinterpret_cast<void *>(mock_SetViewPropertyValue));
  overridePCLStub("View/GetViewParentWindow",
                  reinterpret_cast<void *>(mock_GetViewParentWindow));
  overridePCLStub("ImageWindow/GetImageWindowMainView",
                  reinterpret_cast<void *>(mock_GetImageWindowMainView));
  overridePCLStub("ImageWindow/GetImageWindowCurrentView",
                  reinterpret_cast<void *>(mock_GetImageWindowCurrentView));
  overridePCLStub("Global/ReadSettingsString",
                  reinterpret_cast<void *>(mock_ReadSettingsString));
  overridePCLStub("Global/WriteSettingsString",
                  reinterpret_cast<void *>(mock_WriteSettingsString));
  overridePCLStub("Global/ReadSettingsFlag",
                  reinterpret_cast<void *>(mock_ReadSettingsFlag));
  overridePCLStub("Global/WriteSettingsFlag",
                  reinterpret_cast<void *>(mock_WriteSettingsFlag));
  overridePCLStub("Global/ReadSettingsReal",
                  reinterpret_cast<void *>(mock_ReadSettingsReal));
  overridePCLStub("Global/WriteSettingsReal",
                  reinterpret_cast<void *>(mock_WriteSettingsReal));
  overridePCLStub("Global/ReadSettingsInteger",
                  reinterpret_cast<void *>(mock_ReadSettingsInteger));
  overridePCLStub("Global/WriteSettingsInteger",
                  reinterpret_cast<void *>(mock_WriteSettingsInteger));
  overridePCLStub("Global/ReadSettingsUnsignedInteger",
                  reinterpret_cast<void *>(mock_ReadSettingsUnsignedInteger));
  overridePCLStub("Global/WriteSettingsUnsignedInteger",
                  reinterpret_cast<void *>(mock_WriteSettingsUnsignedInteger));
  overridePCLStub("Global/GetGlobalString",
                  reinterpret_cast<void *>(mock_GetGlobalString));
  overridePCLStub("Global/GetGlobalInteger",
                  reinterpret_cast<void *>(mock_GetGlobalInteger));
  overridePCLStub(
      "InterfaceDefinition/SetInterfaceEditPreferencesRoutine",
      reinterpret_cast<void *>(mock_SetInterfaceEditPreferencesRoutine));
  overridePCLStub(
      "InterfaceDefinition/SetInterfaceProcessImportRoutine",
      reinterpret_cast<void *>(mock_SetInterfaceProcessImportRoutine));
  overridePCLStub(
      "InterfaceDefinition/SetGlobalPreferencesUpdatedNotificationRoutine",
      reinterpret_cast<void *>(
          mock_SetGlobalPreferencesUpdatedNotificationRoutine));
  overridePCLStub(
      "InterfaceDefinition/SetInterfaceProcessValidationRoutine",
      reinterpret_cast<void *>(mock_SetInterfaceProcessValidationRoutine));
  overridePCLStub(
      "ProcessDefinition/SetProcessInterfaceValidationRoutine",
      reinterpret_cast<void *>(mock_SetProcessInterfaceValidationRoutine));
  overridePCLStub("ProcessDefinition/BeginParameterDefinition",
                  reinterpret_cast<void *>(mock_BeginParameterDefinition));
  overridePCLStub(
      "ProcessDefinition/SetParameterProcessVersionRange",
      reinterpret_cast<void *>(mock_SetParameterProcessVersionRange));
  overridePCLStub("ProcessDefinition/SetParameterRequired",
                  reinterpret_cast<void *>(mock_SetParameterRequired));
  overridePCLStub("ProcessDefinition/SetParameterReadOnly",
                  reinterpret_cast<void *>(mock_SetParameterReadOnly));
  overridePCLStub("ProcessDefinition/SetParameterLockRoutine",
                  reinterpret_cast<void *>(mock_SetParameterLockRoutine));
  overridePCLStub("ProcessDefinition/SetParameterAllocationRoutine",
                  reinterpret_cast<void *>(mock_SetParameterAllocationRoutine));
  overridePCLStub(
      "ProcessDefinition/SetParameterLengthQueryRoutine",
      reinterpret_cast<void *>(mock_SetParameterLengthQueryRoutine));
  overridePCLStub("ProcessDefinition/SetDefaultBooleanValue",
                  reinterpret_cast<void *>(mock_SetDefaultBooleanValue));
  overridePCLStub("ProcessDefinition/SetDefaultNumericValue",
                  reinterpret_cast<void *>(mock_SetDefaultNumericValue));
  overridePCLStub("ProcessDefinition/SetValidNumericRange",
                  reinterpret_cast<void *>(mock_SetValidNumericRange));
  overridePCLStub("ProcessDefinition/SetPrecision",
                  reinterpret_cast<void *>(mock_SetPrecision));
  overridePCLStub("ProcessDefinition/SetScientificNotation",
                  reinterpret_cast<void *>(mock_SetScientificNotation));
  overridePCLStub("ProcessDefinition/EndParameterDefinition",
                  reinterpret_cast<void *>(mock_EndParameterDefinition));
  overridePCLStub(
      "ProcessDefinition/SetProcessEditPreferencesRoutine",
      reinterpret_cast<void *>(mock_SetProcessEditPreferencesRoutine));
  overridePCLStub("Process/EditProcessPreferences",
                  reinterpret_cast<void *>(mock_EditProcessPreferences));
  overridePCLStub(
      "ProcessDefinition/SetProcessClassInitializationRoutine",
      reinterpret_cast<void *>(mock_SetProcessClassInitializationRoutine));
  overridePCLStub(
      "ProcessDefinition/SetProcessExecutionPreferencesRoutine",
      reinterpret_cast<void *>(mock_SetProcessExecutionPreferencesRoutine));
  overridePCLStub("Timer/CreateTimer",
                  reinterpret_cast<void *>(mock_CreateTimer));
  overridePCLStub("Timer/GetTimerInterval",
                  reinterpret_cast<void *>(mock_GetTimerInterval));
  overridePCLStub("Timer/SetTimerInterval",
                  reinterpret_cast<void *>(mock_SetTimerInterval));
  overridePCLStub("Timer/GetTimerSingleShot",
                  reinterpret_cast<void *>(mock_GetTimerSingleShot));
  overridePCLStub("Timer/SetTimerSingleShot",
                  reinterpret_cast<void *>(mock_SetTimerSingleShot));
  overridePCLStub("Timer/IsTimerActive",
                  reinterpret_cast<void *>(mock_IsTimerActive));
  overridePCLStub("Timer/StartTimer",
                  reinterpret_cast<void *>(mock_StartTimer));
  overridePCLStub("Timer/StopTimer", reinterpret_cast<void *>(mock_StopTimer));
  overridePCLStub("Timer/SetTimerNotifyEventRoutine",
                  reinterpret_cast<void *>(mock_SetTimerNotifyEventRoutine));
  overridePCLStub("Global/GetProcessStatus",
                  reinterpret_cast<void *>(mock_GetProcessStatus));
  overridePCLStub("Global/GetGlobalFlag",
                  reinterpret_cast<void *>(mock_GetGlobalFlag));
  overridePCLStub("Global/GetGlobalReal",
                  reinterpret_cast<void *>(mock_GetGlobalReal));
  overridePCLStub(
      "InterfaceDefinition/"
      "SetRealTimePreviewGenerationStartNotificationRoutine",
      reinterpret_cast<void *>(
          mock_SetRealTimePreviewGenerationStartNotificationRoutine));
  overridePCLStub(
      "InterfaceDefinition/"
      "SetRealTimePreviewGenerationFinishNotificationRoutine",
      reinterpret_cast<void *>(
          mock_SetRealTimePreviewGenerationFinishNotificationRoutine));
  overridePCLStub(
      "InterfaceDefinition/ExitInterfaceDefinitionContext",
      reinterpret_cast<void *>(mock_ExitInterfaceDefinitionContext));
  overridePCLStub(
      "InterfaceDefinition/SetInterfaceProcessInstantiationRoutine",
      reinterpret_cast<void *>(mock_SetInterfaceProcessInstantiationRoutine));
  overridePCLStub(
      "ProcessDefinition/SetProcessSetServerHandleRoutine",
      reinterpret_cast<void *>(mock_SetProcessSetServerHandleRoutine));
  overridePCLStub(
      "ProcessDefinition/SetProcessClonationRoutine",
      reinterpret_cast<void *>(mock_SetProcessClonationRoutine));
  overridePCLStub(
      "ProcessDefinition/SetProcessAssignmentRoutine",
      reinterpret_cast<void *>(mock_SetProcessAssignmentRoutine));
  overridePCLStub(
      "Process/CreateProcessInstance",
      reinterpret_cast<void *>(mock_CreateProcessInstance));
  overridePCLStub(
      "Process/CloneProcessInstance",
      reinterpret_cast<void *>(mock_CloneProcessInstance));
  overridePCLStub(
      "Process/AssignProcessInstance",
      reinterpret_cast<void *>(mock_AssignProcessInstance));
}

} // namespace blastro
