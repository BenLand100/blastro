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
#include <QDirIterator>
#include <QFile>
#include <QProcess>
#include <QProgressDialog>
#include <QPushButton>
#include <QScrollArea>
#include <QTimer>
#include <QVBoxLayout>
#include <QHBoxLayout>
#include <QWidget>
#include <algorithm>
#include <cstring>
#include <iostream>
#include <mutex>
#include <thread>

#if defined(_WIN32) || defined(_WIN64)
#include <windows.h>

#ifndef RTLD_LAZY
#define RTLD_LAZY 0
#endif
#ifndef RTLD_GLOBAL
#define RTLD_GLOBAL 0
#endif

static thread_local char win32_dlerror_buf[512] = {0};

inline void* dlopen(const char* filename, int) {
    HMODULE h = LoadLibraryA(filename);
    if (!h) {
        DWORD err = GetLastError();
        snprintf(win32_dlerror_buf, sizeof(win32_dlerror_buf), "LoadLibraryA failed with error code %lu", (unsigned long)err);
    }
    return reinterpret_cast<void*>(h);
}

inline void* dlsym(void* handle, const char* symbol) {
    if (!handle) return nullptr;
    return reinterpret_cast<void*>(GetProcAddress(reinterpret_cast<HMODULE>(handle), symbol));
}

inline int dlclose(void* handle) {
    if (!handle) return 0;
    return FreeLibrary(reinterpret_cast<HMODULE>(handle)) ? 0 : -1;
}

inline const char* dlerror() {
    return win32_dlerror_buf;
}
#else
#include <dlfcn.h>
#endif
#include <mutex>

namespace blastro {

bool g_verbosePCL = false;

std::unordered_map<meta_process_handle, PCLProcessInfo> g_processes;
std::unordered_map<std::string, meta_process_handle> g_processIdToHandle;
meta_process_handle g_currentDefiningProcess = nullptr;
PCLModuleInfo *g_currentLoadingModule = nullptr;

std::unordered_map<meta_interface_handle, PCLInterfaceInfo> g_interfaces;
std::unordered_map<std::string, meta_interface_handle> g_interfaceIdToHandle;
meta_interface_handle g_currentDefiningInterface = nullptr;

std::unordered_map<std::string, control_handle> g_interfaceControls;
std::unordered_map<control_handle, api_handle> g_widgetToClient;

std::unordered_map<process_handle,
                   std::unordered_map<ParameterKey, ParameterValue>>
    g_processParameters;
std::unordered_map<meta_parameter_handle, std::string> g_paramHandleToId;
std::unordered_map<std::string, meta_parameter_handle> g_paramIdToHandle;
std::unordered_map<std::string, process_handle> g_interfaceActiveProcess;
PCLImageMock *g_activeImage = nullptr;
PCLBridge *g_pclBridgeInstance = nullptr;
QString g_activeExecutingProcessId;

std::unordered_set<PCLImageMock *> g_heapImages;
std::unordered_map<image_handle, PCLImageMock *> g_attachedImages;

PCLBridge::PCLBridge(QObject *parent) : QObject(parent) {
  g_pclBridgeInstance = this;
  g_verbosePCL = (qEnvironmentVariableIntValue("BLASTRO_DEBUG_PCL") == 1);

  // Configure TensorFlow/CUDA environment variables to prevent greedy GPU VRAM pre-allocation
  if (!qEnvironmentVariableIsSet("TF_FORCE_GPU_ALLOW_GROWTH")) {
    qputenv("TF_FORCE_GPU_ALLOW_GROWTH", "true");
  }
  if (!qEnvironmentVariableIsSet("TF_GPU_ALLOCATOR")) {
    qputenv("TF_GPU_ALLOCATOR", "cuda_malloc_async");
  }

  setupOverrides();
}

PCLBridge::~PCLBridge() {
  unloadModule();
  if (g_pclBridgeInstance == this) {
    g_pclBridgeInstance = nullptr;
  }
}


void PCLBridge::setupOverrides() {
  registerPCLCoreMockOverrides();
  registerPCLWidgetMockOverrides();
}

static bool downloadAndExtractTensorFlow() {
  QString tfDownloadUrl = QString::fromStdString(
      Preferences::instance().getPclTensorflowDownloadUrl());
  if (tfDownloadUrl.isEmpty()) {
    tfDownloadUrl =
        "https://download.starnetastro.com/pixinsight/legacy/"
        "tensorflow-runtime/pixinsight_tensorflow_runtime_linux_TF_x64.zip";
  }

  QString tfLibDir =
      QString::fromStdString(Preferences::instance().getPclLibFolder());
  QDir().mkpath(tfLibDir);

  QProgressDialog progress(
      "Downloading TensorFlow Runtime...\nThis may take a moment.", "Cancel", 0,
      0, nullptr);
  progress.setWindowTitle("Downloading Dependencies");
  progress.setWindowModality(Qt::ApplicationModal);
  progress.setMinimumDuration(0);
  progress.setValue(0);
  progress.show();
  QCoreApplication::processEvents();

  QString tempZip = QDir::temp().filePath("tensorflow_runtime_linux.zip");
  QFile::remove(tempZip);

  QProcess curlProc;
  curlProc.start("curl", QStringList() << "-L" << "-f" << "-o" << tempZip
                                       << tfDownloadUrl);

  while (!curlProc.waitForFinished(100)) {
    QCoreApplication::processEvents();
    if (progress.wasCanceled()) {
      curlProc.kill();
      curlProc.waitForFinished();
      QFile::remove(tempZip);
      return false;
    }
  }

  if (curlProc.exitCode() != 0 || !QFile::exists(tempZip)) {
    qWarning() << "[PCL Bridge] TensorFlow download failed with exit code:"
               << curlProc.exitCode();
    QFile::remove(tempZip);
    return false;
  }

  progress.setLabelText("Extracting TensorFlow Runtime...");
  QCoreApplication::processEvents();

  QProcess unzipProc;
  unzipProc.start("unzip", QStringList()
                               << "-o" << tempZip << "-d" << tfLibDir);

  while (!unzipProc.waitForFinished(100)) {
    QCoreApplication::processEvents();
  }

  QFile::remove(tempZip);

  if (unzipProc.exitCode() != 0) {
    qWarning() << "[PCL Bridge] TensorFlow extraction failed with exit code:"
               << unzipProc.exitCode();
    return false;
  }

  // Scan recursively for libtensorflow.so.2 and libtensorflow_framework.so.2
  // and move them to tfLibDir
  QDirIterator it(tfLibDir,
                  QStringList()
                      << "libtensorflow.so.2" << "libtensorflow_framework.so.2",
                  QDir::Files, QDirIterator::Subdirectories);
  while (it.hasNext()) {
    QString foundPath = it.next();
    QFileInfo fi(foundPath);
    QString destPath = QDir(tfLibDir).filePath(fi.fileName());
    if (QDir(tfLibDir).absolutePath() != fi.absoluteDir().absolutePath()) {
      QFile::remove(destPath);
      QFile::rename(foundPath, destPath);
    }
  }

  qInfo() << "[PCL Bridge] TensorFlow runtime downloaded and extracted "
             "successfully to:"
          << tfLibDir;
  return true;
}

void PCLBridge::preloadLibraries(const QString &libDir) {
  if (libDir.isEmpty()) {
    return;
  }
  QDir dir(libDir);
  if (!dir.exists()) {
    return;
  }
  qInfo() << "[PCL Bridge] Scanning and preloading libraries from:" << libDir;

  // Track canonical paths to avoid dlopening the same physical library multiple times via symlinks/aliases
  QSet<QString> loadedCanonicalPaths;

  // 1. Explicitly pre-load TensorFlow runtime if available in libDir
  QString tfFrameworkPath = dir.filePath("libtensorflow_framework.so.2");
  if (!QFile::exists(tfFrameworkPath)) {
    tfFrameworkPath = dir.filePath("libtensorflow_framework.so");
  }
  QString tfPath = dir.filePath("libtensorflow.so.2");
  if (!QFile::exists(tfPath)) {
    tfPath = dir.filePath("libtensorflow.so");
  }

  if (QFile::exists(tfFrameworkPath)) {
    QFileInfo fi(tfFrameworkPath);
    QString canonical = fi.canonicalFilePath();
    if (!canonical.isEmpty() && !loadedCanonicalPaths.contains(canonical)) {
      qDebug() << "[PCL Bridge] Pre-loading TensorFlow framework from:" << tfFrameworkPath;
      void *handle = dlopen(tfFrameworkPath.toUtf8().constData(), RTLD_LAZY | RTLD_GLOBAL);
      if (handle) {
        loadedCanonicalPaths.insert(canonical);
      } else {
        qWarning() << "[PCL Bridge] Failed to pre-load tensorflow framework:" << dlerror();
      }
    }
  }

  if (QFile::exists(tfPath)) {
    QFileInfo fi(tfPath);
    QString canonical = fi.canonicalFilePath();
    if (!canonical.isEmpty() && !loadedCanonicalPaths.contains(canonical)) {
      qDebug() << "[PCL Bridge] Pre-loading TensorFlow from:" << tfPath;
      void *handle = dlopen(tfPath.toUtf8().constData(), RTLD_LAZY | RTLD_GLOBAL);
      if (handle) {
        loadedCanonicalPaths.insert(canonical);
      } else {
        qWarning() << "[PCL Bridge] Failed to pre-load tensorflow:" << dlerror();
      }
    }
  }

  // 2. Pre-load remaining helper shared libraries, skipping symlinks, TensorFlow duplicates, and internal CUDA sub-libraries
  QStringList filters;
  filters << "*.so" << "*.so.*";

  QDirIterator it(libDir, filters, QDir::Files, QDirIterator::Subdirectories);
  while (it.hasNext()) {
    QString libPath = it.next();
    QFileInfo fi(libPath);

    // Skip symlinks to avoid duplicate dlopen calls on versioned aliases
    if (fi.isSymLink()) {
      continue;
    }

    QString canonical = fi.canonicalFilePath();
    if (canonical.isEmpty() || loadedCanonicalPaths.contains(canonical)) {
      continue;
    }

    QString fileName = fi.fileName();
    // Skip internal CUDA / cuDNN / ONNX provider sub-libraries that cause out-of-order initialization crashes
    if (fileName.startsWith("libcudnn_") || fileName.startsWith("libcublas") ||
        fileName.startsWith("libnccl") || fileName.startsWith("libnv") ||
        fileName.startsWith("libtensorflow") || fileName.startsWith("libonnxruntime_providers_")) {
      continue;
    }

    qDebug() << "[PCL Bridge] Pre-loading library:" << libPath;
    void *handle = dlopen(libPath.toUtf8().constData(), RTLD_LAZY | RTLD_GLOBAL);
    if (handle) {
      loadedCanonicalPaths.insert(canonical);
    } else {
      qDebug() << "[PCL Bridge] Note: Could not dlopen" << libPath << "-" << dlerror();
    }
  }
}

bool PCLBridge::loadModule(const QString &path) {
  // Check if this module is already loaded to avoid duplicates
  for (const auto &mod : m_modules) {
    if (mod.filepath == path) {
      qDebug() << "[PCL Bridge] Module is already loaded:" << path;
      return true;
    }
  }

  // Dynamically pre-load TensorFlow dependencies for RC-Astro *XTerminator
  // plugins.
  {
    QString tfLibDir =
        QString::fromStdString(Preferences::instance().getPclLibFolder());
    QString tfFrameworkPath =
        QDir(tfLibDir).filePath("libtensorflow_framework.so.2");
    QString tfPath = QDir(tfLibDir).filePath("libtensorflow.so.2");

    bool tfFound = QFile::exists(tfPath) && QFile::exists(tfFrameworkPath);
    if (!tfFound) {
      qInfo() << "[PCL Bridge] TensorFlow dependencies not found. Initiating "
                 "automatic download...";
      if (downloadAndExtractTensorFlow()) {
        // Re-evaluate paths after download
        tfFrameworkPath =
            QDir(tfLibDir).filePath("libtensorflow_framework.so.2");
        tfPath = QDir(tfLibDir).filePath("libtensorflow.so.2");
        tfFound = QFile::exists(tfPath) && QFile::exists(tfFrameworkPath);
      }
    }

    if (tfFound) {
      qDebug() << "[PCL Bridge] Pre-loading TensorFlow framework from:"
               << tfFrameworkPath;
      void *tfFrameHandle =
          dlopen(tfFrameworkPath.toUtf8().constData(), RTLD_LAZY | RTLD_GLOBAL);
      if (!tfFrameHandle) {
        qWarning()
            << "[PCL Bridge] Failed to pre-load libtensorflow_framework.so.2:"
            << dlerror();
      }

      qDebug() << "[PCL Bridge] Pre-loading TensorFlow from:" << tfPath;
      void *tfHandle =
          dlopen(tfPath.toUtf8().constData(), RTLD_LAZY | RTLD_GLOBAL);
      if (!tfHandle) {
        qWarning() << "[PCL Bridge] Failed to pre-load libtensorflow.so.2:"
                   << dlerror();
      }
    } else {
      qWarning() << "[PCL Bridge] TensorFlow libraries were not loaded. "
                    "StarNet or XTerminator modules may fail to execute.";
    }
  }

  qDebug() << "[PCL Bridge] Attempting to dlopen:" << path;
  void *libHandle = dlopen(path.toUtf8().constData(), RTLD_LAZY | RTLD_GLOBAL);
  if (!libHandle) {
    qWarning() << "[PCL Bridge] dlopen failed:" << dlerror();
    return false;
  }

  // Resolve entry points
  typedef uint32 (*IdentifyRoutine)(api_module_description **, int32);
  typedef uint32 (*InitializeRoutine)(api_handle, pcl::function_resolver, uint32,
                                      void *);
  typedef int32 (*InstallRoutine)(int32);

  IdentifyRoutine identify = reinterpret_cast<IdentifyRoutine>(
      dlsym(libHandle, "IdentifyPixInsightModule"));
  InitializeRoutine initialize = reinterpret_cast<InitializeRoutine>(
      dlsym(libHandle, "InitializePixInsightModule"));
  InstallRoutine install = reinterpret_cast<InstallRoutine>(
      dlsym(libHandle, "InstallPixInsightModule"));

  if (!identify || !initialize) {
    qWarning()
        << "[PCL Bridge] Missing mandatory PMIDN or PMINI symbols in module.";
    dlclose(libHandle);
    return false;
  }

  // Create a new module info structure and set it as the current loading
  // context
  PCLModuleInfo newModule;
  newModule.libHandle = libHandle;
  newModule.filepath = path;
  g_currentLoadingModule = &newModule;

  // 1. Install with FullInstall first to instantiate the MetaModule and all
  // process/parameter meta-objects!
  if (install) {
    qDebug() << "[PCL Bridge] Running InstallPixInsightModule (FullInstall)...";
    int32 installStatus = install(0); // InstallMode::FullInstall
    if (installStatus != 0) {
      qWarning()
          << "[PCL Bridge] InstallPixInsightModule (FullInstall) failed, code:"
          << installStatus;
      dlclose(libHandle);
      g_currentLoadingModule = nullptr;
      return false;
    }
    qDebug() << "[PCL Bridge] Meta-objects instantiated successfully.";
  } else {
    qWarning() << "[PCL Bridge] Module has no installation entry point "
                  "(PMINS), cannot initialize.";
    dlclose(libHandle);
    g_currentLoadingModule = nullptr;
    return false;
  }

  // 2. Initialize the stubs and overrides now that the meta-objects are
  // instantiated
  if (!m_initialized) {
    initPCLStubs();
    setupOverrides();
    m_initialized = true;
  }

  api_handle hModule = reinterpret_cast<api_handle>(this);
  uint32 status = initialize(hModule, &PCLBridge::resolveCoreFunction,
                             PCL_API_Version, nullptr);
  if (status != 0) {
    qWarning() << "[PCL Bridge] InitializePixInsightModule failed, code:"
               << status;
    dlclose(libHandle);
    g_currentLoadingModule = nullptr;
    return false;
  }

  // 3. Identify the module to get description metadata!
  qDebug() << "[PCL Bridge] Running IdentifyPixInsightModule...";
  status = identify(&newModule.description, 0);
  if (status != 0) {
    qWarning() << "[PCL Bridge] IdentifyPixInsightModule phase 0 failed, code:"
               << status;
    dlclose(libHandle);
    g_currentLoadingModule = nullptr;
    return false;
  }

  status = identify(&newModule.description, 1);
  if (status != 0) {
    qWarning() << "[PCL Bridge] IdentifyPixInsightModule phase 1 failed, code:"
               << status;
    dlclose(libHandle);
    g_currentLoadingModule = nullptr;
    return false;
  }

  if (!newModule.description) {
    qWarning()
        << "[PCL Bridge] Module description is null after identification.";
    dlclose(libHandle);
    g_currentLoadingModule = nullptr;
    return false;
  }

  // Print metadata
  qInfo().noquote()
      << QString("[PCL Bridge] Loaded Module: %1 API Rev: %2 Version: %3")
             .arg(QString::fromUtf8(newModule.description->name))
             .arg(QString::number(newModule.description->apiVersion, 16))
             .arg(QString::fromUtf8(newModule.description->versionInfo));

  // Call the module's OnLoad routine if registered!
  if (newModule.onLoadFn) {
    qDebug() << "[PCL Bridge] Invoking module OnLoad routine...";
    newModule.onLoadFn();
    qDebug() << "[PCL Bridge] Module OnLoad routine finished.";
  }

  // Call the class initialization and execution preferences routines for all
  // registered processes
  for (auto &pair : g_processes) {
    if (pair.second.classInitFn) {
      qDebug()
          << "[PCL Bridge] Invoking process class initialization routine for:"
          << pair.second.id;
      pair.second.classInitFn(pair.first);
      qDebug() << "[PCL Bridge] Process class initialization routine finished.";
    }
    if (pair.second.executionPreferencesFn) {
      qDebug()
          << "[PCL Bridge] Invoking process execution preferences routine for:"
          << pair.second.id;
      pair.second.executionPreferencesFn(pair.first);
      qDebug() << "[PCL Bridge] Process execution preferences routine finished.";
    }
  }

  m_modules.push_back(newModule);
  m_description = newModule.description;
  g_currentLoadingModule = nullptr;

  return true;
}

void PCLBridge::unloadModule() {
  // Join and clean up any running PCL worker threads BEFORE unloading modules
  joinAndClearPCLThreads();

  for (auto &mod : m_modules) {
    if (mod.libHandle) {
      // Call the module's OnUnload routine if registered!
      if (mod.onUnloadFn) {
        qDebug() << "[PCL Bridge] Invoking module OnUnload routine for:"
                 << mod.filepath;
        mod.onUnloadFn();
      }

      // If identify is loaded, call PMIDN phase 0xff for cleanup
      typedef uint32 (*IdentifyRoutine)(api_module_description **, int32);
      IdentifyRoutine identify = reinterpret_cast<IdentifyRoutine>(
          dlsym(mod.libHandle, "IdentifyPixInsightModule"));
      if (identify && mod.description) {
        identify(&mod.description, 0xff);
      }

      dlclose(mod.libHandle);
      qInfo() << "[PCL Bridge] Module unloaded:" << mod.filepath;
    }
  }

  m_modules.clear();
  m_description = nullptr;
  m_initialized = false;

  g_processes.clear();
  g_processIdToHandle.clear();
  g_interfaces.clear();
  g_interfaceIdToHandle.clear();
  g_interfaceControls.clear();
  g_activeImage = nullptr;
}

bool PCLBridge::executeProcess(const QString &processId,
                               std::vector<ImageBufferPtr> &buffers) {
  if (!m_initialized) {
    qWarning()
        << "[PCL Bridge] Cannot execute process, no module loaded/initialized.";
    return false;
  }

  if (buffers.empty()) {
    qWarning()
        << "[PCL Bridge] Cannot execute process, no image buffers provided.";
    return false;
  }

  auto idIt = g_processIdToHandle.find(processId.toStdString());
  if (idIt == g_processIdToHandle.end()) {
    qWarning() << "[PCL Bridge] Process ID not found:" << processId;
    return false;
  }

  meta_process_handle hMeta = idIt->second;
  const auto &info = g_processes[hMeta];

  if (!info.createFn) {
    qWarning() << "[PCL Bridge] Process has no creation routine:" << processId;
    return false;
  }

  ProcessExecutionGuard execGuard(processId);

  qDebug() << "[PCL Bridge] Creating process instance for:" << processId;
  process_handle hProcess = info.createFn(hMeta);
  if (!hProcess) {
    qWarning() << "[PCL Bridge] Failed to instantiate process:" << processId;
    return false;
  }

  if (hProcess && info.setServerHandleFn) {
    qDebug() << "[PCL Bridge] Injecting server handle into process instance...";
    info.setServerHandleFn(hProcess, hProcess);
  }

  if (info.initFn) {
    qDebug() << "[PCL Bridge] Initializing process instance...";
    info.initFn(hProcess);
  }

  // Build the mock image and view structures
  PCLImageMock imgMock;
  imgMock.width = buffers[0]->width();
  imgMock.height = buffers[0]->height();
  imgMock.numChannels = buffers.size();
  imgMock.bitsPerSample = 32;
  imgMock.isFloat = true;
  imgMock.colorSpace = (buffers.size() == 1) ? 0 : 1;
  imgMock.wrappedBuffers = buffers;
  imgMock.updatePointers();
  g_activeImage = &imgMock;

  PCLViewMock viewMock;
  viewMock.magic = 0x56494557;
  viewMock.id = "BLastroActiveView";
  viewMock.hImage = &imgMock;

  PCLWindowMock windowMock;
  windowMock.mainView = &viewMock;
  viewMock.parentWindow = &windowMock;

  qDebug() << "[PCL Bridge] Executing process on image:" << imgMock.width << "x"
           << imgMock.height << "with" << imgMock.numChannels << "channels";
  bool success = false;
  if (info.executeFn) {
    success = info.executeFn(&viewMock, hProcess);
  } else if (info.executeGlobalFn) {
    qWarning() << "[PCL Bridge] Process only supports global execution, "
                  "executing globally...";
    success = info.executeGlobalFn(hProcess);
  } else {
    qWarning() << "[PCL Bridge] Process has no execution routine!";
  }

  qDebug() << "[PCL Bridge] Process execution finished, status:"
           << (success ? "Success" : "Failed");

  // Clean up
  if (info.destroyFn) {
    info.destroyFn(hProcess);
  }
  g_processParameters.erase(hProcess);
  g_activeImage = nullptr;

  return success;
}

bool PCLBridge::isProcessRegistered(const QString &processId) const {
  return g_processIdToHandle.find(processId.toStdString()) !=
         g_processIdToHandle.end();
}

std::vector<QString> PCLBridge::registeredProcesses() const {
  std::vector<QString> list;
  for (const auto &pair : g_processIdToHandle) {
    list.push_back(QString::fromStdString(pair.first));
  }
  return list;
}

void *PCLBridge::resolveCoreFunction(const char *funcName) {
  return getPCLStub(funcName);
}

bool PCLBridge::executeProcessInstance(const QString &processId, void *hProcess,
                                       std::vector<ImageBufferPtr> &buffers) {
  if (!m_initialized) {
    qWarning() << "[PCL Bridge] Cannot execute process instance, no module "
                  "loaded/initialized.";
    return false;
  }

  if (!hProcess) {
    qWarning()
        << "[PCL Bridge] Cannot execute process instance, null process handle.";
    return false;
  }

  if (buffers.empty()) {
    qWarning() << "[PCL Bridge] Cannot execute process instance, no image "
                  "buffers provided.";
    return false;
  }

  auto idIt = g_processIdToHandle.find(processId.toStdString());
  if (idIt == g_processIdToHandle.end()) {
    qWarning() << "[PCL Bridge] Process ID not found:" << processId;
    return false;
  }

  meta_process_handle hMeta = idIt->second;
  const auto &info = g_processes[hMeta];

  ProcessExecutionGuard execGuard(processId);

  // Build the mock image and view structures
  PCLImageMock imgMock;
  imgMock.width = buffers[0]->width();
  imgMock.height = buffers[0]->height();
  imgMock.numChannels = buffers.size();
  imgMock.bitsPerSample = 32;
  imgMock.isFloat = true;
  imgMock.colorSpace = (buffers.size() == 1) ? 0 : 1;
  imgMock.wrappedBuffers = buffers;
  imgMock.updatePointers();
  g_activeImage = &imgMock;

  PCLViewMock viewMock;
  viewMock.magic = 0x56494557;
  viewMock.id = "BLastroActiveView";
  viewMock.hImage = &imgMock;

  PCLWindowMock windowMock;
  windowMock.mainView = &viewMock;
  viewMock.parentWindow = &windowMock;

  qDebug() << "[PCL Bridge] Executing process instance on image:"
           << imgMock.width << "x" << imgMock.height << "with"
           << imgMock.numChannels << "channels";
  bool success = false;
  if (info.executeFn) {
    success = info.executeFn(&viewMock, hProcess);
  } else if (info.executeGlobalFn) {
    qWarning() << "[PCL Bridge] Process only supports global execution, "
                  "executing globally...";
    success = info.executeGlobalFn(hProcess);
  } else {
    qWarning() << "[PCL Bridge] Process has no execution routine!";
  }

  qDebug() << "[PCL Bridge] Process instance execution finished, status:"
           << (success ? "Success" : "Failed");
  g_activeImage = nullptr;
  return success;
}

class MDIShrinkFilter : public QObject {
public:
    explicit MDIShrinkFilter(QObject *parent = nullptr) : QObject(parent) {}
protected:
    bool eventFilter(QObject *obj, QEvent *event) override {
        if (event->type() == QEvent::LayoutRequest || event->type() == QEvent::Resize) {
            QWidget *w = qobject_cast<QWidget*>(obj);
            if (w) {
                QWidget *p = w->parentWidget();
                while (p) {
                    if (p->inherits("QMdiSubWindow")) {
                        qDebug() << "[MDIShrinkFilter] hostWidget sizeHint:" << w->sizeHint() 
                                 << "MDI window current size:" << p->size();
                        // Queue the adjustSize so the layout has time to finish evaluating
                        QTimer::singleShot(0, p, [p]() {
                            p->adjustSize();
                        });
                        break;
                    }
                    p = p->parentWidget();
                }
            }
        }
        return QObject::eventFilter(obj, event);
    }
};

static PCLSubWindowFactory s_subWindowFactory;
static PCLExecuteProcessHandler s_executeProcessHandler;

bool PCLBridge::launchInterface(const QString &processId,
                                QWidget * /*parentWindow*/) {
  if (!m_initialized) {
    qWarning() << "[PCL Bridge] Cannot launch interface, no module "
                  "loaded/initialized.";
    return false;
  }

  std::string idStr = processId.toStdString();
  auto idIt = g_interfaceIdToHandle.find(idStr);
  if (idIt == g_interfaceIdToHandle.end()) {
    qWarning() << "[PCL Bridge] Interface ID not found:" << processId;
    return false;
  }

  meta_interface_handle hMeta = idIt->second;
  const auto &info = g_interfaces[hMeta];

  if (!info.initFn) {
    qWarning() << "[PCL Bridge] Interface has no initialization routine:"
               << processId;
    return false;
  }

  qDebug() << "[PCL Bridge] Launching interface for:" << processId;

  // Create the host widget (main MDI window content)
  QWidget *hostWidget = new QWidget();
  hostWidget->setWindowTitle(processId + " Process Interface");
  hostWidget->installEventFilter(new MDIShrinkFilter(hostWidget));

  // Create a container widget specifically for the plugin's controls
  QWidget *pluginContainer = new QWidget(hostWidget);

  // Create the Apply button
  QPushButton *applyButton =
      new QPushButton("Apply to Active Image", hostWidget);
  applyButton->setStyleSheet("QPushButton {"
                             "   background-color: #007acc;"
                             "   border: 1px solid #005999;"
                             "   border-radius: 4px;"
                             "   color: #ffffff;"
                             "   font-weight: bold;"
                             "   padding: 8px 16px;"
                             "   font-size: 12px;"
                             "}"
                             "QPushButton:hover {"
                             "   background-color: #008be5;"
                             "}"
                             "QPushButton:pressed {"
                             "   background-color: #005999;"
                             "}");

  // Create a vertical layout for the host widget
  QVBoxLayout *mainLayout = new QVBoxLayout(hostWidget);
  mainLayout->setContentsMargins(10, 10, 10, 10);
  mainLayout->setSpacing(10);
  mainLayout->setSizeConstraint(QLayout::SetFixedSize); // Lock window to fit content perfectly

  // Add the plugin container and the apply button to the main layout
  mainLayout->addWidget(pluginContainer, 0); // No stretch factor needed now that we are FixedSize

  // Create a horizontal layout for the bottom button bar
  QHBoxLayout *buttonBar = new QHBoxLayout();
  QPushButton *prefsButton = nullptr;

  bool processHasPrefs = false;
  pcl::process_edit_preferences_routine procEditPrefsFn = nullptr;
  auto procPrefsIdIt = g_processIdToHandle.find(idStr);
  if (procPrefsIdIt != g_processIdToHandle.end()) {
    meta_process_handle hMetaProcess = procPrefsIdIt->second;
    const auto &procInfo = g_processes[hMetaProcess];
    processHasPrefs = procInfo.hasEditPreferences;
    procEditPrefsFn = procInfo.editPreferencesFn;
  }

  if (info.editPreferencesFn || processHasPrefs) {
    prefsButton =
        new QPushButton(QString::fromUtf8("🔧 Preferences"), hostWidget);
    prefsButton->setStyleSheet("QPushButton {"
                               "   background-color: #2a2a2a;"
                               "   border: 1px solid #444;"
                               "   border-radius: 4px;"
                               "   color: #ffffff;"
                               "   font-weight: bold;"
                               "   padding: 8px 16px;"
                               "   font-size: 12px;"
                               "}"
                               "QPushButton:hover {"
                               "   background-color: #3a3a3a;"
                               "}"
                               "QPushButton:pressed {"
                               "   background-color: #1a1a1a;"
                               "}");
    buttonBar->addWidget(prefsButton);
  }
  buttonBar->addStretch();
  buttonBar->addWidget(applyButton);
  mainLayout->addLayout(buttonBar);

  // Apply dark theme stylesheet to match application dark mode
  hostWidget->setStyleSheet(
      "QWidget { background-color: #121212; color: #ffffff; }"
      "QWidget:disabled { color: #555555; }"
      "QPushButton { background-color: #2a2a2a; border: 1px solid #444; "
      "border-radius: 4px; padding: 6px 12px; color: #ffffff; }"
      "QPushButton:disabled { background-color: #1a1a1a; color: #555555; "
      "border-color: #222; }"
      "QPushButton:hover { background-color: #3a3a3a; }"
      "QPushButton:hover:disabled { background-color: #1a1a1a; }"
      "QGroupBox { border: 1px solid #444; border-radius: 6px; margin-top: "
      "12px; padding: 12px; font-weight: bold; }"
      "QGroupBox:disabled { border-color: #222; color: #555555; }"
      "QGroupBox::title { subcontrol-origin: margin; left: 8px; padding: 0 "
      "3px; }"
      "QLabel { color: #dddddd; }"
      "QLabel:disabled { color: #555555; }"
      "QComboBox { background-color: #2a2a2a; border: 1px solid #444; "
      "border-radius: 4px; padding: 4px; color: #ffffff; }"
      "QComboBox:disabled { background-color: #1a1a1a; color: #555555; "
      "border-color: #222; }"
      "QSpinBox { background-color: #2a2a2a; border: 1px solid #444; "
      "border-radius: 4px; padding: 4px; color: #ffffff; }"
      "QSpinBox:disabled { background-color: #1a1a1a; color: #555555; "
      "border-color: #222; }"
      "QSlider::groove:horizontal { border: 1px solid #444; height: 6px; "
      "background: #2a2a2a; border-radius: 3px; }"
      "QSlider::groove:horizontal:disabled { border-color: #222; background: "
      "#1a1a1a; }"
      "QSlider::handle:horizontal { background: #3a8ee6; width: 14px; margin: "
      "-4px 0; border-radius: 7px; }"
      "QSlider::handle:horizontal:disabled { background: #555555; }");

  interface_handle hInterface = const_cast<void *>(hMeta);
  control_handle hParentControl =
      reinterpret_cast<control_handle>(pluginContainer);

  std::cout << "[PCL Bridge] launchInterface: processId = " << processId.toStdString() << " hInterface = " << hInterface << std::endl;

  g_interfaceControls[idStr] = hParentControl;

  // 1. Ensure a valid hProcess (instance) exists before initializing the interface
  process_handle hProcess = nullptr;
  meta_process_handle hMetaProcess = nullptr;
  auto procIt = g_processIdToHandle.find(processId.toStdString());
  if (procIt != g_processIdToHandle.end()) {
    hMetaProcess = procIt->second;
    const auto &procInfo = g_processes[hMetaProcess];
    if (procInfo.createFn) {
      std::cout << "[PCL Bridge] Instantiating process instance for interface launch..." << std::endl;
      hProcess = procInfo.createFn(hMetaProcess);
    }
    if (hProcess && procInfo.setServerHandleFn) {
      std::cout << "[PCL Bridge] Injecting server handle into process instance..." << std::endl;
      procInfo.setServerHandleFn(hProcess, hProcess);
    }
    if (hProcess && procInfo.initFn) {
      procInfo.initFn(hProcess);
    }
  }

  // 2. Call the interface's initialization callback with a valid hProcess in place!
  std::cout << "[PCL Bridge] Calling interface initialization callback (initFn)..." << std::endl;
  info.initFn(hInterface, hParentControl);
  std::cout << "[PCL Bridge] Interface initialization callback completed." << std::endl;

  // 3. Call the interface's launch routine (launchFn) if present!
  if (info.launchFn) {
    std::cout << "[PCL Bridge] Calling interface launch routine (launchFn)..." << std::endl;
    api_bool dynamic = false;
    uint32 flags = 0;
    bool launchOk =
        info.launchFn(hInterface, hMetaProcess, hProcess, &dynamic, &flags);
    std::cout << "[PCL Bridge] Interface launch routine returned: " << launchOk
              << ", dynamic: " << (bool)dynamic << std::endl;
  }

  // Resolve any show/hide routines that were registered on hInterface during initFn or launchFn!
  bindPendingPCLInterfaceRoutines(hInterface);

  // 4. Import the process parameters into the interface!
  if (info.importProcessFn && hProcess) {
    std::cout << "[PCL Bridge] Calling interface process import routine (importProcessFn)..." << std::endl;
    info.importProcessFn(hInterface, hProcess);
    std::cout << "[PCL Bridge] Interface process import routine completed." << std::endl;
  }

  // Fire top-level showRoutine if present on targetWidget to force layout sync!
  firePCLInterfaceShowRoutine(hInterface);

  // 5. Run post-import global preference update & validation calls to synchronize control visibility & states!
  if (info.globalPrefUpdatedFn) {
    std::cout << "[PCL Bridge] Calling interface global preferences updated notification..." << std::endl;
    info.globalPrefUpdatedFn(hInterface);
    std::cout << "[PCL Bridge] Interface global preferences updated notification completed." << std::endl;
  }

  if (info.validateProcessFn && hProcess) {
    std::cout << "[PCL Bridge] Calling interface process validation routine (validateProcessFn)..." << std::endl;
    std::vector<char16_type> errorBuf(1024, 0);
    api_bool valid = info.validateProcessFn(hInterface, hProcess, errorBuf.data(), errorBuf.size() - 1);
    std::cout << "[PCL Bridge] Interface process validation routine returned: " << (bool)valid << std::endl;
  }

  if (hMetaProcess && hProcess) {
    const auto &procInfo = g_processes[hMetaProcess];
    if (procInfo.validateInterfaceFn) {
      std::cout << "[PCL Bridge] Calling process-interface validation routine (validateInterfaceFn)..." << std::endl;
      api_bool valid = procInfo.validateInterfaceFn(hProcess, hInterface);
      std::cout << "[PCL Bridge] Process-interface validation routine returned: " << (bool)valid << std::endl;
    }
  }

  // Connect the Apply button to execute the process on the active image
  QObject::connect(
      applyButton, &QPushButton::clicked,
      [processId, hProcess]() {
        if (s_executeProcessHandler && s_executeProcessHandler(processId, hProcess)) {
          // Process executed successfully via host window
        } else {
          qWarning() << "[PCL Bridge] Cannot apply process: process execution handler failed or not set.";
        }
      });

  // Connect the Preferences button if available
  if (prefsButton) {
    QObject::connect(
        prefsButton, &QPushButton::clicked,
        [info, hInterface, procEditPrefsFn, hMetaProcess, hProcess]() {
          if (info.editPreferencesFn) {
            qDebug() << "[PCL Bridge] Invoking interface edit preferences "
                        "routine...";
            info.editPreferencesFn(hInterface);
            qDebug()
                << "[PCL Bridge] Interface edit preferences routine finished.";
          } else if (procEditPrefsFn) {
            qDebug()
                << "[PCL Bridge] Invoking process edit preferences routine...";
            procEditPrefsFn(hMetaProcess);
            qDebug()
                << "[PCL Bridge] Process edit preferences routine finished.";
          }

          // Notify the interface that global preferences have been updated
          if (info.globalPrefUpdatedFn) {
            qDebug() << "[PCL Bridge] Calling interface global preferences "
                        "updated notification after edit...";
            info.globalPrefUpdatedFn(hInterface);
          }

          // Re-validate process after preferences edit!
          if (info.validateProcessFn && hProcess) {
            qDebug() << "[PCL Bridge] Calling interface process validation "
                        "routine after edit...";
            std::vector<char16_type> errorBuf(1024, 0);
            info.validateProcessFn(hInterface, hProcess, errorBuf.data(),
                                   errorBuf.size() - 1);
          }
          if (hMetaProcess && hProcess) {
            auto it = g_processes.find(hMetaProcess);
            if (it != g_processes.end() && it->second.validateInterfaceFn) {
              qDebug() << "[PCL Bridge] Calling process-interface validation "
                          "routine after edit...";
              it->second.validateInterfaceFn(hProcess, hInterface);
            }
          }

          // Also notify the process that execution preferences might have
          // changed!
          if (hMetaProcess) {
            auto it = g_processes.find(hMetaProcess);
            if (it != g_processes.end() && it->second.executionPreferencesFn) {
              qDebug() << "[PCL Bridge] Invoking process execution preferences "
                          "routine after edit...";
              it->second.executionPreferencesFn(hMetaProcess);
              qDebug() << "[PCL Bridge] Process execution preferences routine "
                          "finished.";
            }
          }
        });
  }

  // Connect host widget destruction to process cleanup
  auto procIdItDest = g_processIdToHandle.find(idStr);
  meta_process_handle hMetaDest = (procIdItDest != g_processIdToHandle.end())
                                      ? procIdItDest->second
                                      : nullptr;
  auto destInfo =
      (hMetaDest != nullptr) ? g_processes[hMetaDest] : PCLProcessInfo();

  if (hProcess) {
    g_interfaceActiveProcess[idStr] = hProcess;
  }

  QObject::connect(hostWidget, &QObject::destroyed, [destInfo, hProcess, idStr]() {
    qDebug() << "[PCL Bridge] Host widget destroyed. Cleaning up process "
                "instance...";
    if (hProcess && destInfo.destroyFn) {
      destInfo.destroyFn(hProcess);
    }
    g_processParameters.erase(hProcess);
    g_interfaceActiveProcess.erase(idStr);
  });

  QString title = processId + " Process Interface";
  if (s_subWindowFactory) {
    s_subWindowFactory(hostWidget, processId, title);
  } else {
    hostWidget->show();
  }

  return true;
}

void PCLBridge::setSubWindowFactory(PCLSubWindowFactory factory) {
  s_subWindowFactory = std::move(factory);
}

void PCLBridge::setExecuteProcessHandler(PCLExecuteProcessHandler handler) {
  s_executeProcessHandler = std::move(handler);
}

std::map<std::string, std::string>
PCLBridge::captureProcessParameters(const QString &processId) const {
  std::map<std::string, std::string> out;
  auto actIt = g_interfaceActiveProcess.find(processId.toStdString());
  if (actIt == g_interfaceActiveProcess.end() || !actIt->second) {
    return out;
  }
  auto procIt = g_processParameters.find(actIt->second);
  if (procIt == g_processParameters.end()) {
    return out;
  }
  for (const auto &kv : procIt->second) {
    auto nameIt = g_paramHandleToId.find(kv.first.param);
    if (nameIt == g_paramHandleToId.end()) continue;
    std::string key = nameIt->second;
    if (kv.first.rowIndex > 0) {
      key += "#" + std::to_string(kv.first.rowIndex);
    }
    QByteArray raw(reinterpret_cast<const char *>(kv.second.data.data()),
                   static_cast<int>(kv.second.data.size()));
    out[key] = std::to_string(kv.second.type) + ":" + raw.toBase64().toStdString();
  }
  return out;
}

bool PCLBridge::applyProcessParameters(const QString &processId,
                                       const std::map<std::string, std::string> &params) {
  std::string idStr = processId.toStdString();
  auto actIt = g_interfaceActiveProcess.find(idStr);
  if (actIt == g_interfaceActiveProcess.end() || !actIt->second) {
    return false;
  }
  process_handle hProcess = actIt->second;
  for (const auto &kv : params) {
    std::string baseKey = kv.first;
    pcl::size_type rowIdx = 0;
    auto hashPos = baseKey.find('#');
    if (hashPos != std::string::npos) {
      try { rowIdx = static_cast<pcl::size_type>(std::stoul(baseKey.substr(hashPos + 1))); } catch (...) {}
      baseKey = baseKey.substr(0, hashPos);
    }
    auto hIt = g_paramIdToHandle.find(baseKey);
    if (hIt == g_paramIdToHandle.end()) continue;

    auto colonPos = kv.second.find(':');
    if (colonPos == std::string::npos) continue;
    uint32 pType = 0;
    try { pType = static_cast<uint32>(std::stoul(kv.second.substr(0, colonPos))); } catch (...) { continue; }
    QByteArray decoded = QByteArray::fromBase64(QByteArray::fromStdString(kv.second.substr(colonPos + 1)));

    ParameterKey pKey{hIt->second, rowIdx};
    ParameterValue pVal;
    pVal.type = pType;
    pVal.data.assign(reinterpret_cast<const uint8_t *>(decoded.constData()),
                     reinterpret_cast<const uint8_t *>(decoded.constData()) + decoded.size());
    g_processParameters[hProcess][pKey] = std::move(pVal);
  }

  // Ask PCL interface to import/refresh from updated process instance if supported
  auto ifIt = g_interfaceIdToHandle.find(idStr);
  if (ifIt != g_interfaceIdToHandle.end()) {
    auto infoIt = g_interfaces.find(ifIt->second);
    if (infoIt != g_interfaces.end() && infoIt->second.importProcessFn) {
      infoIt->second.importProcessFn(const_cast<void *>(ifIt->second), hProcess);
    }
  }
  return true;
}

bool PCLBridge::executeProcessWithParameters(const QString &processId,
                                             const std::map<std::string, std::string> &params,
                                             std::vector<ImageBufferPtr> &buffers) {
  std::string idStr = processId.toStdString();
  auto actIt = g_interfaceActiveProcess.find(idStr);
  if (actIt != g_interfaceActiveProcess.end() && actIt->second) {
    if (!params.empty()) {
      applyProcessParameters(processId, params);
    }
    return executeProcessInstance(processId, actIt->second, buffers);
  }
  return executeProcess(processId, buffers);
}

} // namespace blastro
