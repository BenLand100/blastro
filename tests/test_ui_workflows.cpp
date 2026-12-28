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

#include "core/GrayscaleImage.h"
#include "core/ImageMetadata.h"
#include "core/Preferences.h"
#include "io/FitsIO.h"
#include "ui/ImageView.h"
#include "ui/WorkspaceArea.h"
#include "ui/MinimizedImageTile.h"
#include "ui/ToolbarIconHelper.h"
#include "ui/ToolbarManager.h"
#include <QMainWindow>

#include <QApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QGraphicsPixmapItem>
#include <QImage>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QMouseEvent>
#include <QProcess>
#include <QProcessEnvironment>
#include <QStyle>
#include <QStyleOptionTitleBar>

#include <fitsio.h>
#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <iostream>
#include <random>
#include <string>
#include <vector>

// Always-active assertion (not stripped in Release / NDEBUG builds)
#undef assert
#define assert(expr) \
    do { \
        if (!(expr)) { \
            std::cerr << "Assertion failed: " << #expr << " at " << __FILE__ << ":" << __LINE__ << std::endl; \
            std::exit(1); \
        } \
    } while (0)

using namespace blastro;

namespace {

struct SynthStar {
    double x;
    double y;
    double peakR;
    double peakG;
    double peakB;
    double sigma;
};

std::vector<SynthStar> makeStarField(int width, int height) {
    std::mt19937 rng(42);
    std::uniform_real_distribution<double> ux(24.0, width - 24.0);
    std::uniform_real_distribution<double> uy(24.0, height - 24.0);
    std::uniform_real_distribution<double> uflux(0.18, 0.55);
    std::uniform_real_distribution<double> ucolor(0.85, 1.15);

    std::vector<SynthStar> stars;
    for (int i = 0; i < 35; ++i) {
        double f = uflux(rng);
        stars.push_back({ux(rng), uy(rng), f * ucolor(rng), f, f * ucolor(rng), 2.0});
    }
    return stars;
}

void writeFitsFrame(const std::string& path,
                    const GrayscaleImagePtr& img,
                    const std::string& imageType,
                    double exptime,
                    const std::string& filter,
                    const std::string& bayerPat = "") {
    ImageMetadata meta;
    meta.exposureTime = exptime;
    meta.gain = 100.0;
    meta.filter = filter;
    meta.fitsKeywords["IMAGETYP"] = imageType;
    meta.fitsKeywords["EXPTIME"] = std::to_string(exptime);
    meta.fitsKeywords["GAIN"] = "100";
    meta.fitsKeywords["XBINNING"] = "1";
    meta.fitsKeywords["YBINNING"] = "1";
    if (!filter.empty()) {
        meta.fitsKeywords["FILTER"] = filter;
    }
    if (!bayerPat.empty()) {
        meta.fitsKeywords["BAYERPAT"] = bayerPat;
    }
    img->setMetadata(meta);

    FitsIO fits;
    bool ok = fits.writeImage(path, ImageVariant{img});
    assert(ok && "Failed to write synthetic FITS frame");
}

void generateOscDataset(const QString& dataDir) {
    QDir().mkpath(dataDir);
    const int W = 256;
    const int H = 256;
    const auto stars = makeStarField(W, H);
    std::mt19937 rng(1001);
    std::normal_distribution<float> noise(0.0f, 0.0015f);

    const float biasLevel = 0.02f;
    const float darkRate = 0.0005f; // per second

    // 3 Bias frames
    for (int i = 0; i < 3; ++i) {
        auto img = std::make_shared<GrayscaleImage>(W, H);
        float* d = img->buffer()->data();
        for (int p = 0; p < W * H; ++p) d[p] = biasLevel + noise(rng);
        writeFitsFrame(QDir(dataDir).filePath(QString("bias_%1.fits").arg(i)).toStdString(),
                       img, "Bias", 0.001, "OSC", "RGGB");
    }

    // 3 Dark frames (60s)
    for (int i = 0; i < 3; ++i) {
        auto img = std::make_shared<GrayscaleImage>(W, H);
        float* d = img->buffer()->data();
        for (int p = 0; p < W * H; ++p) d[p] = biasLevel + darkRate * 60.0f + noise(rng);
        writeFitsFrame(QDir(dataDir).filePath(QString("dark_%1.fits").arg(i)).toStdString(),
                       img, "Dark", 60.0, "OSC", "RGGB");
    }

    // 3 Flat frames (1s) with mild vignetting
    for (int i = 0; i < 3; ++i) {
        auto img = std::make_shared<GrayscaleImage>(W, H);
        float* d = img->buffer()->data();
        for (int y = 0; y < H; ++y) {
            for (int x = 0; x < W; ++x) {
                double dx = (x - W * 0.5) / (W * 0.5);
                double dy = (y - H * 0.5) / (H * 0.5);
                float vig = 1.0f - 0.12f * static_cast<float>(dx * dx + dy * dy);
                d[y * W + x] = biasLevel + 0.45f * vig + noise(rng);
            }
        }
        writeFitsFrame(QDir(dataDir).filePath(QString("flat_%1.fits").arg(i)).toStdString(),
                       img, "Flat", 1.0, "OSC", "RGGB");
    }

    // 4 dithered RGGB Bayer-mosaic Light frames (60s)
    const double shifts[4][2] = {{0.0, 0.0}, {3.0, -2.0}, {-2.0, 3.0}, {2.0, 2.0}};
    for (int i = 0; i < 4; ++i) {
        auto img = std::make_shared<GrayscaleImage>(W, H);
        float* d = img->buffer()->data();
        for (int y = 0; y < H; ++y) {
            for (int x = 0; x < W; ++x) {
                double dx = (x - W * 0.5) / (W * 0.5);
                double dy = (y - H * 0.5) / (H * 0.5);
                float vig = 1.0f - 0.12f * static_cast<float>(dx * dx + dy * dy);

                // RGGB Bayer channel: (0,0)=R, (1,0)=G, (0,1)=G, (1,1)=B
                bool evenRow = (y % 2 == 0);
                bool evenCol = (x % 2 == 0);
                int ch = (evenRow && evenCol) ? 0 : ((!evenRow && !evenCol) ? 2 : 1);

                // Slight color cast + linear gradient in sky background
                float sky = (ch == 0 ? 0.045f : (ch == 1 ? 0.055f : 0.038f))
                            + 0.015f * static_cast<float>(x) / W;

                float starSignal = 0.0f;
                for (const auto& st : stars) {
                    double sx = st.x + shifts[i][0];
                    double sy = st.y + shifts[i][1];
                    double r2 = (x - sx) * (x - sx) + (y - sy) * (y - sy);
                    if (r2 < 64.0) {
                        double peak = (ch == 0) ? st.peakR : ((ch == 1) ? st.peakG : st.peakB);
                        starSignal += static_cast<float>(peak * std::exp(-r2 / (2.0 * st.sigma * st.sigma)));
                    }
                }

                d[y * W + x] = biasLevel + darkRate * 60.0f + (sky + starSignal) * vig + noise(rng);
            }
        }
        writeFitsFrame(QDir(dataDir).filePath(QString("light_%1.fits").arg(i)).toStdString(),
                       img, "Light", 60.0, "OSC", "RGGB");
    }
}

void generateMonoDataset(const QString& dataDir) {
    QDir().mkpath(dataDir);
    const int W = 256;
    const int H = 256;
    const auto stars = makeStarField(W, H);
    std::mt19937 rng(2002);
    std::normal_distribution<float> noise(0.0f, 0.0012f);

    const float biasLevel = 0.015f;
    const float darkRate = 0.0004f;

    // 3 Bias frames
    for (int i = 0; i < 3; ++i) {
        auto img = std::make_shared<GrayscaleImage>(W, H);
        float* d = img->buffer()->data();
        for (int p = 0; p < W * H; ++p) d[p] = biasLevel + noise(rng);
        writeFitsFrame(QDir(dataDir).filePath(QString("bias_%1.fits").arg(i)).toStdString(),
                       img, "Bias", 0.001, "None");
    }

    // 3 Dark frames (120s)
    for (int i = 0; i < 3; ++i) {
        auto img = std::make_shared<GrayscaleImage>(W, H);
        float* d = img->buffer()->data();
        for (int p = 0; p < W * H; ++p) d[p] = biasLevel + darkRate * 120.0f + noise(rng);
        writeFitsFrame(QDir(dataDir).filePath(QString("dark_%1.fits").arg(i)).toStdString(),
                       img, "Dark", 120.0, "None");
    }

    const std::vector<std::string> filters = {"Ha", "OIII"};
    const double shifts[4][2] = {{0.0, 0.0}, {2.5, -1.5}, {-2.0, 2.5}, {1.5, 2.0}};

    for (size_t fIdx = 0; fIdx < filters.size(); ++fIdx) {
        const std::string& flt = filters[fIdx];
        const double filterOffsetX = (fIdx == 1) ? 4.0 : 0.0;
        const double filterOffsetY = (fIdx == 1) ? -3.0 : 0.0;

        // 3 Flat frames per filter
        for (int i = 0; i < 3; ++i) {
            auto img = std::make_shared<GrayscaleImage>(W, H);
            float* d = img->buffer()->data();
            for (int y = 0; y < H; ++y) {
                for (int x = 0; x < W; ++x) {
                    double dx = (x - W * 0.5) / (W * 0.5);
                    double dy = (y - H * 0.5) / (H * 0.5);
                    float vig = 1.0f - 0.10f * static_cast<float>(dx * dx + dy * dy);
                    d[y * W + x] = biasLevel + 0.50f * vig + noise(rng);
                }
            }
            writeFitsFrame(QDir(dataDir).filePath(QString("flat_%1_%2.fits").arg(QString::fromStdString(flt)).arg(i)).toStdString(),
                           img, "Flat", 2.0, flt);
        }

        // 4 Light frames per filter (120s)
        for (int i = 0; i < 4; ++i) {
            auto img = std::make_shared<GrayscaleImage>(W, H);
            float* d = img->buffer()->data();
            for (int y = 0; y < H; ++y) {
                for (int x = 0; x < W; ++x) {
                    double dx = (x - W * 0.5) / (W * 0.5);
                    double dy = (y - H * 0.5) / (H * 0.5);
                    float vig = 1.0f - 0.10f * static_cast<float>(dx * dx + dy * dy);
                    float sky = 0.04f + 0.012f * static_cast<float>(y) / H;

                    float starSignal = 0.0f;
                    for (const auto& st : stars) {
                        double sx = st.x + shifts[i][0] + filterOffsetX;
                        double sy = st.y + shifts[i][1] + filterOffsetY;
                        double r2 = (x - sx) * (x - sx) + (y - sy) * (y - sy);
                        if (r2 < 64.0) {
                            starSignal += static_cast<float>(st.peakG * std::exp(-r2 / (2.0 * st.sigma * st.sigma)));
                        }
                    }

                    d[y * W + x] = biasLevel + darkRate * 120.0f + (sky + starSignal) * vig + noise(rng);
                }
            }
            writeFitsFrame(QDir(dataDir).filePath(QString("light_%1_%2.fits").arg(QString::fromStdString(flt)).arg(i)).toStdString(),
                           img, "Light", 120.0, flt);
        }
    }
}

void runAndVerifyWorkflow(const QString& blastroBin,
                          const QString& workflowJsonPath,
                          const QString& expectedMode,
                          int expectedMasters,
                          const QString& expectedType) {
    QProcess proc;
    QProcessEnvironment env = QProcessEnvironment::systemEnvironment();
    env.insert("QT_QPA_PLATFORM", "offscreen");
    proc.setProcessEnvironment(env);
    proc.setProcessChannelMode(QProcess::MergedChannels);

    QStringList args;
    args << "--no-restore" << "--run-workflow" << workflowJsonPath << "--exit";

    proc.start(blastroBin, args);
    assert(proc.waitForStarted(10000) && "Failed to start blastro binary");
    bool finished = proc.waitForFinished(180000);
    QString output = QString::fromUtf8(proc.readAllStandardOutput());
    if (!finished || proc.exitCode() != 0) {
        std::cerr << "Workflow process output:\n" << output.toStdString() << std::endl;
    }
    assert(finished && "blastro workflow timed out");
    assert(proc.exitStatus() == QProcess::NormalExit && "blastro workflow crashed");
    assert(proc.exitCode() == 0 && "blastro workflow returned non-zero exit code");

    // Verify workflow_report.json and all outputs live inside {output_dir}/process/
    QFile wfFile(workflowJsonPath);
    assert(wfFile.open(QIODevice::ReadOnly));
    QJsonObject wfSpec = QJsonDocument::fromJson(wfFile.readAll()).object();
    QString baseOutDir = wfSpec["output_dir"].toString();
    QString processDir = QDir(baseOutDir).filePath("process");
    QString reportPath = QDir(processDir).filePath("workflow_report.json");
    assert(QFile::exists(reportPath) && "process/workflow_report.json not found");
    // Ensure no files were written directly into baseOutDir outside process/
    assert(QDir(baseOutDir).entryList(QDir::Files).isEmpty() && "Unexpected files written directly to base output_dir");

    QFile repFile(reportPath);
    assert(repFile.open(QIODevice::ReadOnly));
    QJsonObject report = QJsonDocument::fromJson(repFile.readAll()).object();

    assert(report["status"].toString() == "success");
    assert(report["mode"].toString() == expectedMode);
    QJsonArray masters = report["masters"].toArray();
    assert(masters.size() == expectedMasters);

    for (const QJsonValue& mv : masters) {
        QJsonObject m = mv.toObject();
        assert(m["type"].toString() == expectedType);
        assert(m["width"].toInt() > 100);
        assert(m["height"].toInt() > 100);

        QString fitsPath = m["fits_path"].toString();
        QString pngPath = m["png_path"].toString();
        QString shotPath = m["screenshot_path"].toString();

        assert(QFileInfo(fitsPath).size() > 0 && "Output FITS missing or empty");
        assert(QFileInfo(pngPath).size() > 0 && "Output PNG missing or empty");
        assert(QFileInfo(shotPath).size() > 0 && "Output UI screenshot missing or empty");

        // Verify autostretched pixel range is sane (not all zeros / not all NaNs)
        if (expectedType == "RGB") {
            QJsonObject stats = m["stats"].toObject();
            for (const char* ch : {"R", "G", "B"}) {
                QJsonObject cs = stats[ch].toObject();
                assert(cs["nan_fraction"].toDouble() < 0.25);
                assert(cs["max"].toDouble() > 0.1);
                assert(cs["median"].toDouble() > 0.01 && cs["median"].toDouble() < 0.95);
            }
        } else {
            QJsonObject stats = m["stats"].toObject();
            assert(stats["nan_fraction"].toDouble() < 0.25);
            assert(stats["max"].toDouble() > 0.1);
            assert(stats["median"].toDouble() > 0.01 && stats["median"].toDouble() < 0.95);
        }
    }
}

} // namespace

int main(int argc, char** argv) {
    if (qEnvironmentVariableIsEmpty("QT_QPA_PLATFORM")) {
        qputenv("QT_QPA_PLATFORM", "offscreen");
    }
    QApplication app(argc, argv);

    QString blastroBin = (argc > 1) ? QString::fromLocal8Bit(argv[1])
                                    : QDir(QCoreApplication::applicationDirPath()).filePath("blastro");
    if (!QFile::exists(blastroBin)) {
        std::cerr << "Error: blastro executable not found at " << blastroBin.toStdString() << std::endl;
        return 1;
    }

    const std::filesystem::path tmpRoot =
        std::filesystem::temp_directory_path() / "blastro_ui_workflow_tests";
    std::error_code ec;
    std::filesystem::remove_all(tmpRoot, ec);
    std::filesystem::create_directories(tmpRoot, ec);

    std::cout << "========================================" << std::endl;
    std::cout << "Starting BLastro End-to-End UI Workflow Tests..." << std::endl;
    std::cout << "Binary: " << blastroBin.toStdString() << std::endl;
    std::cout << "========================================" << std::endl;

    // 1. Full OSC UI Workflow
    {
        std::cout << "Running OSC full UI workflow (PPW -> ColorCalib -> Autostretch -> Export)... " << std::flush;
        QString oscDataDir = QString::fromStdString((tmpRoot / "osc_raw").string());
        QString oscOutDir  = QString::fromStdString((tmpRoot / "osc_out").string());
        generateOscDataset(oscDataDir);

        QJsonObject spec;
        spec["name"] = "Synthetic OSC Full UI Test";
        spec["mode"] = "osc";
        spec["input_dirs"] = QJsonArray{oscDataDir};
        spec["output_dir"] = oscOutDir;
        spec["ppw"] = QJsonObject{
            {"debayer", true},
            {"bayer_pattern", "RGGB"},
            {"debayer_method", "bilinear"},
            {"align_method", "drizzle"},
            {"drizzle_scale", 1.0},
            {"run_bge", true},
            {"autocrop", true},
            {"platesolve_stacks", false},
            {"keep_intermediate", false}
        };
        spec["post_steps"] = QJsonObject{
            {"color_calibration", "auto"},
            {"autostretch", true},
            {"autostretch_level", 1},
            {"save_fits", true},
            {"save_png", true},
            {"save_screenshot", true}
        };

        QString oscJsonPath = QString::fromStdString((tmpRoot / "osc_workflow.json").string());
        QFile f(oscJsonPath);
        assert(f.open(QIODevice::WriteOnly));
        f.write(QJsonDocument(spec).toJson(QJsonDocument::Indented));
        f.close();

        runAndVerifyWorkflow(blastroBin, oscJsonPath, "osc", 1, "RGB");
        std::cout << "PASSED" << std::endl;
    }

    // 2. Full MONO UI Workflow (2 filters: Ha + OIII with mutual alignment)
    {
        std::cout << "Running MONO full UI workflow (PPW Ha+OIII -> Autostretch -> Export)... " << std::flush;
        QString monoDataDir = QString::fromStdString((tmpRoot / "mono_raw").string());
        QString monoOutDir  = QString::fromStdString((tmpRoot / "mono_out").string());
        generateMonoDataset(monoDataDir);

        QJsonObject spec;
        spec["name"] = "Synthetic MONO Full UI Test";
        spec["mode"] = "mono";
        spec["input_dirs"] = QJsonArray{monoDataDir};
        spec["output_dir"] = monoOutDir;
        spec["ppw"] = QJsonObject{
            {"debayer", false},
            {"align_method", "drizzle"},
            {"drizzle_scale", 1.0},
            {"align_mutually", true},
            {"run_bge", true},
            {"autocrop", true},
            {"platesolve_stacks", false},
            {"keep_intermediate", false}
        };
        spec["post_steps"] = QJsonObject{
            {"color_calibration", "none"},
            {"autostretch", true},
            {"autostretch_level", 1},
            {"save_fits", true},
            {"save_png", true},
            {"save_screenshot", true}
        };

        QString monoJsonPath = QString::fromStdString((tmpRoot / "mono_workflow.json").string());
        QFile f(monoJsonPath);
        assert(f.open(QIODevice::WriteOnly));
        f.write(QJsonDocument(spec).toJson(QJsonDocument::Indented));
        f.close();

        runAndVerifyWorkflow(blastroBin, monoJsonPath, "mono", 2, "Grayscale");
        std::cout << "PASSED" << std::endl;
    }

    // 3. Composable `steps` Pipeline Test (load -> if -> foreach -> algorithm+preset -> save)
    {
        std::cout << "Running composable `steps` pipeline workflow (presets + if + foreach + algorithm + save)... " << std::flush;
        QString stepsDir = QString::fromStdString((tmpRoot / "steps_test").string());
        QString stepsOutDir = QString::fromStdString((tmpRoot / "steps_out").string());
        QDir().mkpath(stepsDir);

        // Write synthetic linear grayscale FITS
        auto synth = std::make_shared<GrayscaleImage>(64, 64);
        float* ptr = synth->buffer()->data();
        for (int y = 0; y < 64; ++y) {
            for (int x = 0; x < 64; ++x) {
                ptr[y * 64 + x] = 0.02f + 0.0005f * x + 0.0003f * y;
            }
        }
        QString inFits = QDir(stepsDir).filePath("input.fits");
        writeFitsFrame(inFits.toStdString(), synth, "Light", 60.0, "L");

        // Write portable preset pack
        QJsonObject presetPack;
        presetPack["schema_version"] = 1;
        presetPack["format"] = "blastro_presets";
        presetPack["presets"] = QJsonArray{
            QJsonObject{
                {"target_type", "algorithm"},
                {"target_id", "Stretching"},
                {"name", "Gentle Auto"},
                {"params", QJsonObject{{"mode", "autostretch"}, {"level", "1"}}}
            }
        };
        QString presetsPath = QDir(stepsDir).filePath("test.blpresets.json");
        {
            QFile pf(presetsPath);
            assert(pf.open(QIODevice::WriteOnly));
            pf.write(QJsonDocument(presetPack).toJson(QJsonDocument::Indented));
        }

        // Write composable steps workflow JSON
        QJsonObject spec;
        spec["name"] = "Composable Steps Pipeline Test";
        spec["output_dir"] = stepsOutDir;
        spec["presets_file"] = presetsPath;
        spec["steps"] = QJsonArray{
            QJsonObject{{"type", "load"}, {"path", inFits}, {"name", "raw_img"}},
            QJsonObject{
                {"type", "if"},
                {"condition", "is_gray:raw_img"},
                {"then", QJsonArray{
                    QJsonObject{
                        {"type", "algorithm"},
                        {"name", "BackgroundExtraction"},
                        {"input", "raw_img"},
                        {"output", "bge_img"},
                        {"params", QJsonObject{{"method", "Polynomial"}, {"order", 1}, {"grid_size", 4}}}
                    }
                }}
            },
            QJsonObject{
                {"type", "foreach"},
                {"items", QJsonArray{"bge_img"}},
                {"var", "cur"},
                {"steps", QJsonArray{
                    QJsonObject{
                        {"type", "algorithm"},
                        {"name", "Stretching"},
                        {"preset", "Gentle Auto"},
                        {"input", "${cur}"},
                        {"output", "${cur}_stretched"}
                    },
                    QJsonObject{
                        {"type", "save"},
                        {"input", "${cur}_stretched"},
                        {"path", "${output_dir}/${cur}_stretched.fits"}
                    },
                    QJsonObject{
                        {"type", "save"},
                        {"input", "${cur}_stretched"},
                        {"path", "${output_dir}/${cur}_stretched.png"}
                    }
                }}
            }
        };

        QString stepsJsonPath = QDir(stepsDir).filePath("steps_workflow.json");
        {
            QFile sf(stepsJsonPath);
            assert(sf.open(QIODevice::WriteOnly));
            sf.write(QJsonDocument(spec).toJson(QJsonDocument::Indented));
        }

        QProcess proc;
        QProcessEnvironment env = QProcessEnvironment::systemEnvironment();
        env.insert("QT_QPA_PLATFORM", "offscreen");
        proc.setProcessEnvironment(env);
        proc.setProcessChannelMode(QProcess::MergedChannels);
        proc.start(blastroBin, QStringList{"--no-restore", "--run-workflow", stepsJsonPath, "--exit"});
        assert(proc.waitForStarted(10000));
        bool ok = proc.waitForFinished(120000);
        if (!ok || proc.exitCode() != 0) {
            std::cerr << "Composable workflow output:\n" << proc.readAllStandardOutput().toStdString() << std::endl;
        }
        assert(ok && proc.exitStatus() == QProcess::NormalExit && proc.exitCode() == 0);

        QString procDir = QDir(stepsOutDir).filePath("process");
        assert(QFile::exists(QDir(procDir).filePath("bge_img_stretched.fits")));
        assert(QFile::exists(QDir(procDir).filePath("bge_img_stretched.png")));
        QFile repFile(QDir(procDir).filePath("workflow_report.json"));
        assert(repFile.open(QIODevice::ReadOnly));
        QJsonObject rep = QJsonDocument::fromJson(repFile.readAll()).object();
        assert(rep["status"].toString() == "success");
        assert(rep["steps"].toArray().size() >= 5);
        std::cout << "PASSED" << std::endl;
    }

    // ─── Test 4: History-Generated Disk-Batch Workflow (image_op + stretch_state + FITS history) ───
    {
        std::cout << "[4/4] Running History-Compiled Disk-Batch Workflow (image_op + stretch_state + FITS history)... " << std::flush;
        QString histDir = QDir(QString::fromStdString(tmpRoot.string())).filePath("history_batch_test");
        QString outDir = QDir(histDir).filePath("out");
        QDir().mkpath(outDir);

        auto makeTestImg = [](float offset) {
            auto g = std::make_shared<GrayscaleImage>(48, 36);
            for (int y = 0; y < 36; ++y) {
                for (int x = 0; x < 48; ++x) {
                    g->buffer()->data()[y * 48 + x] = offset + 0.005f * x + 0.002f * y;
                }
            }
            return g;
        };

        QString in1 = QDir(histDir).filePath("frame1.fits");
        QString in2 = QDir(histDir).filePath("frame2.fits");
        FitsIO fits;
        assert(fits.writeImage(in1.toStdString(), makeTestImg(0.05f)));
        assert(fits.writeImage(in2.toStdString(), makeTestImg(0.10f)));

        OperationHistory hist;
        hist.push(OperationRecord::makeImageOp("flip_vertical"));
        hist.push(OperationRecord::makeImageOp("crop", {{"x", "4"}, {"y", "4"}, {"width", "40"}, {"height", "28"}}));
        QJsonObject sState;
        sState["mode"] = 0; // HT
        sState["blackpoint"] = QJsonArray{0.02, 0.0, 0.0, 0.0, 0.0, 0.0};
        sState["whitepoint"] = QJsonArray{0.95, 1.0, 1.0, 1.0, 1.0, 1.0};
        sState["midpoint"] = QJsonArray{0.35, 0.5, 0.5, 0.5, 0.5, 0.5};
        hist.push(OperationRecord::makeAlgorithm("Stretching", {{"mode", "histogram"}}, sState));

        WorkflowExportOptions opts;
        opts.workflowName = "History Batch Replay";
        opts.targetMode = WorkflowExportOptions::TargetMode::DiskFiles;
        opts.diskInputFiles = {in1, in2};
        opts.outputDir = outDir;
        opts.outputSuffix = "_proc";
        opts.outputFormat = "fits";
        QJsonObject wfSpec = hist.toWorkflowJson(opts);

        QString wfPath = QDir(histDir).filePath("history_workflow.blworkflow.json");
        {
            QFile f(wfPath);
            assert(f.open(QIODevice::WriteOnly));
            f.write(QJsonDocument(wfSpec).toJson(QJsonDocument::Indented));
        }

        QProcess proc;
        QProcessEnvironment env = QProcessEnvironment::systemEnvironment();
        env.insert("QT_QPA_PLATFORM", "offscreen");
        proc.setProcessEnvironment(env);
        proc.setProcessChannelMode(QProcess::MergedChannels);
        proc.start(blastroBin, QStringList{"--no-restore", "--run-workflow", wfPath, "--exit"});
        assert(proc.waitForStarted(10000));
        bool ok = proc.waitForFinished(120000);
        if (!ok || proc.exitCode() != 0) {
            std::cerr << "History workflow output:\n" << proc.readAllStandardOutput().toStdString() << std::endl;
        }
        assert(ok && proc.exitStatus() == QProcess::NormalExit && proc.exitCode() == 0);

        for (const char* stem : {"frame1_proc.fits", "frame2_proc.fits"}) {
            QString outPath = QDir(outDir).filePath(QString::fromLatin1(stem));
            assert(QFile::exists(outPath));
            auto loaded = std::get<GrayscaleImagePtr>(fits.readImage(outPath.toStdString()));
            assert(loaded->width() == 40 && loaded->height() == 28);
            // Verify recorded history was serialized into the output FITS file!
            assert(loaded->metadata().operationHistory.cursor() == 3);
            assert(loaded->metadata().operationHistory.entries()[0].name == "flip_vertical");
            assert(loaded->metadata().operationHistory.entries()[1].name == "crop");
            assert(loaded->metadata().operationHistory.entries()[2].name == "Stretching");
        }
        std::cout << "PASSED" << std::endl;
    }

    // -------------------------------------------------------------------------
    // Scenario 5: CLI flags (-i, --run-algo, --opts, --process-dir, --clean-cache)
    // -------------------------------------------------------------------------
    {
        std::cout << "  [5/5] Running CLI flags (-i, --run-algo, --opts, --process-dir, --clean-cache)..." << std::flush;
        QString cliDir = QString::fromStdString((tmpRoot / "cli_flags").string());
        QString procDir = QDir(cliDir).filePath("proc");
        QDir().mkpath(QDir(procDir).filePath("cache"));
        // Seed a dummy cache file to verify --clean-cache removes it
        QString dummyCacheFile = QDir(procDir).filePath("cache/dummy.txt");
        {
            QFile f(dummyCacheFile);
            assert(f.open(QIODevice::WriteOnly));
            f.write("stale");
        }
        assert(QFile::exists(dummyCacheFile));

        auto img = std::make_shared<GrayscaleImage>(32, 32);
        std::fill_n(img->buffer()->data(), 32 * 32, 0.25f);
        QString inFits = QDir(cliDir).filePath("cli_in.fits");
        FitsIO fits;
        assert(fits.writeImage(inFits.toStdString(), img));

        QProcess proc;
        QProcessEnvironment env = QProcessEnvironment::systemEnvironment();
        env.insert("QT_QPA_PLATFORM", "offscreen");
        proc.setProcessEnvironment(env);
        proc.setProcessChannelMode(QProcess::MergedChannels);
        proc.start(blastroBin, QStringList{
            "--no-restore",
            "--process-dir", procDir,
            "--clean-cache",
            "-i", inFits,
            "--run-algo", "PixelMath",
            "--opts", "color_space=Grayscale,expr_k=Image1*2,output_name=cli_out",
            "--exit"
        });
        assert(proc.waitForStarted(10000));
        bool ok = proc.waitForFinished(60000);
        if (!ok || proc.exitCode() != 0) {
            std::cerr << "CLI flags test output:\n" << proc.readAllStandardOutput().toStdString() << std::endl;
        }
        assert(ok && proc.exitStatus() == QProcess::NormalExit && proc.exitCode() == 0);
        assert(!QFile::exists(dummyCacheFile) && "--clean-cache should have removed cache directory");
        std::cout << "PASSED" << std::endl;
    }

    // -------------------------------------------------------------------------
    // Scenario 6: Offscreen ImageView rendering regression (16-bit unsigned + real reference FITS)
    // Catches normalization/LUT bugs where images open as pure white or pure black.
    // -------------------------------------------------------------------------
    {
        std::cout << "  [6/6] Running ImageView offscreen rendering regression (16-bit unsigned & real FITS)... " << std::flush;

        auto extractRenderedImage = [](ImageView& view) -> QImage {
            view.resize(128, 128);
            view.fitToWindow();
            QApplication::processEvents();
            return view.viewport()->grab().toImage().convertToFormat(QImage::Format_RGB888);
        };

        auto checkRenderedNotWhiteOrBlack = [&](ImageView& view, const ImageVariant& var,
                                                int maxNormalMedian, int minAutoMedian, int maxAutoMedian) {
            view.setImage(var);
            view.setDisplayMode(ImageView::Normal);
            QImage normImg = extractRenderedImage(view);
            assert(!normImg.isNull() && normImg.width() > 0 && normImg.height() > 0);

            std::vector<int> normLuma;
            int whiteCount = 0;
            int totalSamples = 0;
            int maxLuma = 0;
            const int stepY = std::max(1, normImg.height() / 64);
            const int stepX = std::max(1, normImg.width() / 64);
            for (int y = 0; y < normImg.height(); y += stepY) {
                const uchar* row = normImg.constScanLine(y);
                for (int x = 0; x < normImg.width(); x += stepX) {
                    int luma = (row[3 * x] + row[3 * x + 1] + row[3 * x + 2]) / 3;
                    normLuma.push_back(luma);
                    if (luma >= 254) ++whiteCount;
                    if (luma > maxLuma) maxLuma = luma;
                    ++totalSamples;
                }
            }
            std::nth_element(normLuma.begin(), normLuma.begin() + normLuma.size() / 2, normLuma.end());
            int normMed = normLuma[normLuma.size() / 2];
            assert(normMed <= maxNormalMedian && "Normal mode rendered too bright (possible unnormalized FITS -> pure white)");
            assert(whiteCount < totalSamples / 10 && "Normal mode clipped to pure white");
            assert(maxLuma > 0 && "Normal mode rendered pure black");

            view.setDisplayMode(ImageView::Autostretch);
            QImage autoImg = extractRenderedImage(view);
            assert(!autoImg.isNull());
            std::vector<int> autoLuma;
            int autoWhiteCount = 0;
            for (int y = 0; y < autoImg.height(); y += stepY) {
                const uchar* row = autoImg.constScanLine(y);
                for (int x = 0; x < autoImg.width(); x += stepX) {
                    int luma = (row[3 * x] + row[3 * x + 1] + row[3 * x + 2]) / 3;
                    autoLuma.push_back(luma);
                    if (luma >= 254) ++autoWhiteCount;
                }
            }
            std::nth_element(autoLuma.begin(), autoLuma.begin() + autoLuma.size() / 2, autoLuma.end());
            int autoMed = autoLuma[autoLuma.size() / 2];
            assert(autoMed >= minAutoMedian && autoMed <= maxAutoMedian && "Autostretch median out of expected midtone range");
            assert(autoWhiteCount < totalSamples / 4 && "Autostretch clipped to pure white");
        };

        // 6a. Synthetic 16-bit unsigned camera FITS (USHORT_IMG / BZERO=32768)
        QString synthU16Path = QString::fromStdString((tmpRoot / "synth_u16_sky.fits").string());
        {
            fitsfile* fptr = nullptr;
            int status = 0;
            long naxes[2] = {128, 128};
            assert(fits_create_file(&fptr, ("!" + synthU16Path.toStdString()).c_str(), &status) == 0);
            assert(fits_create_img(fptr, USHORT_IMG, 2, naxes, &status) == 0);
            std::vector<uint16_t> px(128 * 128);
            std::mt19937 rng(12345);
            std::normal_distribution<double> noise(950.0, 25.0);
            for (int y = 0; y < 128; ++y) {
                for (int x = 0; x < 128; ++x) {
                    double v = std::clamp(noise(rng), 0.0, 65535.0);
                    double dx = x - 64.0, dy = y - 64.0;
                    v += 25000.0 * std::exp(-(dx * dx + dy * dy) / 6.0);
                    px[y * 128 + x] = static_cast<uint16_t>(std::clamp(v, 0.0, 65535.0));
                }
            }
            assert(fits_write_img(fptr, TUSHORT, 1, 128 * 128, px.data(), &status) == 0);
            assert(fits_close_file(fptr, &status) == 0);
        }

        FitsIO fits;
        ImageView view;
        checkRenderedNotWhiteOrBlack(view, fits.readImage(synthU16Path.toStdString()),
                                     /*maxNormalMedian=*/20, /*minAutoMedian=*/8, /*maxAutoMedian=*/120);

        // 6b. Real cropped reference FITS files when present on disk
        QString refRoot = QString::fromUtf8(BLASTRO_SOURCE_DIR) + "/tests/reference";
        QString oscRef = refRoot + "/sh2_190_osc/Light/2026-11-10_Sh2-190_Heart_Nebula_Light_001.fits";
        QString rgbRef = refRoot + "/sh2_190_osc_crop_1024.fits";
        if (QFile::exists(oscRef)) {
            checkRenderedNotWhiteOrBlack(view, fits.readImage(oscRef.toStdString()),
                                         /*maxNormalMedian=*/40, /*minAutoMedian=*/8, /*maxAutoMedian=*/120);
        }
        if (QFile::exists(rgbRef)) {
            checkRenderedNotWhiteOrBlack(view, fits.readImage(rgbRef.toStdString()),
                                         /*maxNormalMedian=*/40, /*minAutoMedian=*/8, /*maxAutoMedian=*/120);
        }

        // 6c. Zoomed-in rendering (>1:1): nearest-neighbor by default, bilinear when enabled in Preferences
        {
            auto checker = std::make_shared<GrayscaleImage>(4, 4);
            float* d = checker->buffer()->data();
            for (int y = 0; y < 4; ++y) {
                for (int x = 0; x < 4; ++x) {
                    d[y * 4 + x] = ((x + y) % 2 == 0) ? 0.0f : 1.0f;
                }
            }
            const bool savedPref = Preferences::instance().getInterpolateZoomedPixels();

            ImageView zoomView;
            zoomView.resize(64, 64);
            zoomView.setImage(checker);
            zoomView.resetTransform();
            zoomView.scale(16.0, 16.0); // 16:1 zoom so each source pixel spans 16x16 viewport pixels
            zoomView.centerOn(2.0, 2.0);
            zoomView.show();
            QCoreApplication::processEvents();

            auto countMidGrays = [&zoomView]() {
                QImage grab = zoomView.viewport()->grab().toImage().convertToFormat(QImage::Format_RGB888);
                int midCount = 0;
                for (int y = 0; y < grab.height(); ++y) {
                    const uchar* row = grab.constScanLine(y);
                    for (int x = 0; x < grab.width(); ++x) {
                        int v = row[3 * x];
                        if (v > 5 && v < 250 && v != 30) { // exclude background #1e1e1e (30)
                            ++midCount;
                        }
                    }
                }
                return midCount;
            };

            Preferences::instance().setInterpolateZoomedPixels(false);
            zoomView.viewport()->update();
            QCoreApplication::processEvents();
            assert(countMidGrays() == 0 && "Nearest-neighbor zoomed-in rendering must not produce interpolated grays");

            Preferences::instance().setInterpolateZoomedPixels(true);
            zoomView.viewport()->update();
            QCoreApplication::processEvents();
            assert(countMidGrays() > 0 && "Bilinear zoomed-in rendering must produce interpolated grays");

            Preferences::instance().setInterpolateZoomedPixels(savedPref);
        }

        // 6d. Raw OSC / CFA preview modes (RGB per pixel & on-the-fly bilinear debayer)
        {
            // Synthetic 8x8 raw RGGB image: R=0.8, G=0.4, B=0.2
            auto rawOsc = std::make_shared<GrayscaleImage>(8, 8);
            rawOsc->metadata().fitsKeywords["BAYERPAT"] = "'RGGB'";
            float* d = rawOsc->buffer()->data();
            for (int y = 0; y < 8; ++y) {
                for (int x = 0; x < 8; ++x) {
                    const bool evenX = (x % 2 == 0);
                    const bool evenY = (y % 2 == 0);
                    if (evenX && evenY)       d[y * 8 + x] = 0.8f; // R
                    else if (!evenX && !evenY) d[y * 8 + x] = 0.2f; // B
                    else                      d[y * 8 + x] = 0.4f; // G
                }
            }

            ImageView cfaView;
            cfaView.resize(64, 64);
            cfaView.setImage(rawOsc);
            cfaView.resetTransform();
            cfaView.scale(8.0, 8.0); // 8:1 zoom so each source pixel spans 8x8 viewport pixels
            cfaView.centerOn(4.0, 4.0);
            cfaView.show();
            QCoreApplication::processEvents();

            assert(cfaView.hasBayerMetadata());
            assert(cfaView.resolvedCfaPattern() == "RGGB");
            assert(!cfaView.isCfaPreviewActive());

            // 1) RGB per pixel (CFA Mosaic): interior pixels must be pure R, pure G, or pure B
            cfaView.setCfaPreviewMode(ImageView::CfaMosaic);
            assert(cfaView.isCfaPreviewActive());
            cfaView.viewport()->update();
            QCoreApplication::processEvents();
            {
                QImage grab = cfaView.viewport()->grab().toImage().convertToFormat(QImage::Format_RGB888);
                int pureR = 0, pureG = 0, pureB = 0, mixed = 0;
                for (int y = 8; y < grab.height() - 8; ++y) {
                    const uchar* row = grab.constScanLine(y);
                    for (int x = 8; x < grab.width() - 8; ++x) {
                        int r = row[3 * x], g = row[3 * x + 1], b = row[3 * x + 2];
                        if (r > 180 && g == 0 && b == 0) ++pureR;
                        else if (r == 0 && g > 80 && b == 0) ++pureG;
                        else if (r == 0 && g == 0 && b > 30) ++pureB;
                        else if (!(r == 30 && g == 30 && b == 30)) ++mixed;
                    }
                }
                assert(pureR > 0 && pureG > 0 && pureB > 0 && "CFA Mosaic must render pure R, G, and B photosites");
                assert(mixed == 0 && "CFA Mosaic zoomed-in pixels must not mix channels");
            }

            // 2) On-the-fly Bilinear Debayer: every interior pixel has all three channels ~ (0.8, 0.4, 0.2)
            cfaView.setCfaPreviewMode(ImageView::CfaDebayer);
            cfaView.viewport()->update();
            QCoreApplication::processEvents();
            {
                QImage grab = cfaView.viewport()->grab().toImage().convertToFormat(QImage::Format_RGB888);
                int matched = 0;
                for (int y = 16; y < grab.height() - 16; ++y) {
                    const uchar* row = grab.constScanLine(y);
                    for (int x = 16; x < grab.width() - 16; ++x) {
                        int r = row[3 * x], g = row[3 * x + 1], b = row[3 * x + 2];
                        assert(std::abs(r - 204) <= 2 && "Debayered R channel mismatch");
                        assert(std::abs(g - 102) <= 2 && "Debayered G channel mismatch");
                        assert(std::abs(b - 51) <= 2 && "Debayered B channel mismatch");
                        ++matched;
                    }
                }
                assert(matched > 0);
            }

            // 3) Pattern override BGGR swaps R and B
            cfaView.setCfaPatternOverride("BGGR");
            assert(cfaView.resolvedCfaPattern() == "BGGR");
            cfaView.viewport()->update();
            QCoreApplication::processEvents();
            {
                QImage grab = cfaView.viewport()->grab().toImage().convertToFormat(QImage::Format_RGB888);
                const uchar* row = grab.constScanLine(grab.height() / 2);
                int cx = grab.width() / 2;
                int r = row[3 * cx], g = row[3 * cx + 1], b = row[3 * cx + 2];
                assert(std::abs(r - 51) <= 2 && std::abs(g - 102) <= 2 && std::abs(b - 204) <= 2 &&
                       "BGGR pattern override must swap R and B channels");
            }

            // 4) 4-channel histogram & serialization round-trip
            auto hists = cfaView.getHistogram(256);
            assert(hists.size() == 4 && "Active CFA preview must produce 4-channel [L, R, G, B] histogram");
            QJsonObject state = cfaView.serializeViewState();
            ImageView restoredView;
            restoredView.setImage(rawOsc);
            restoredView.restoreViewState(state);
            assert(restoredView.cfaPreviewMode() == ImageView::CfaDebayer);
            assert(restoredView.cfaPatternOverride() == "BGGR");
        }

        std::cout << "PASSED" << std::endl;
    }

    // 7. MDI subwindow maximize button restores original dimensions
    {
        std::cout << "  [7/7] MDI subwindow maximize button restores original dimensions... " << std::flush;
        WorkspaceArea area;
        area.resize(1280, 960);
        area.show();
        QCoreApplication::processEvents();

        // 7a. Standard widget subwindow: resize -> click maximize button -> restores original size & preserves position
        auto* content = new QWidget();
        content->setMinimumSize(120, 100);
        QMdiSubWindow* sub = area.addSubWindow(content);
        assert(sub != nullptr);
        sub->setAttribute(Qt::WA_DeleteOnClose, false);
        sub->resize(420, 310);
        sub->move(60, 45);
        sub->show();
        QCoreApplication::processEvents();

        const QSize origSize = sub->size();
        assert(origSize == QSize(420, 310));

        sub->move(140, 110);
        sub->resize(900, 650);
        QCoreApplication::processEvents();
        assert(sub->size() == QSize(900, 650));

        // Synthesize a left-click on the titlebar Maximize button
        QStyleOptionTitleBar opt;
        opt.initFrom(sub);
        opt.titleBarFlags = sub->windowFlags();
        opt.titleBarState = sub->windowState();
        opt.subControls = QStyle::SC_All;
        const int tbh = sub->style()->pixelMetric(QStyle::PM_TitleBarHeight, &opt, sub);
        opt.rect = QRect(0, 0, sub->width(), tbh);
        const QRect maxBtnRect = sub->style()->subControlRect(
            QStyle::CC_TitleBar, &opt, QStyle::SC_TitleBarMaxButton, sub);
        assert(!maxBtnRect.isEmpty());
        const QPointF clickPos(maxBtnRect.center());
        QMouseEvent moveEv(QEvent::MouseMove, clickPos, sub->mapToGlobal(clickPos),
                           Qt::NoButton, Qt::NoButton, Qt::NoModifier);
        QMouseEvent pressEv(QEvent::MouseButtonPress, clickPos, sub->mapToGlobal(clickPos),
                            Qt::LeftButton, Qt::LeftButton, Qt::NoModifier);
        QMouseEvent releaseEv(QEvent::MouseButtonRelease, clickPos, sub->mapToGlobal(clickPos),
                              Qt::LeftButton, Qt::NoButton, Qt::NoModifier);
        QCoreApplication::sendEvent(sub, &moveEv);
        QCoreApplication::sendEvent(sub, &pressEv);
        QCoreApplication::sendEvent(sub, &releaseEv);
        QCoreApplication::processEvents();

        assert(!sub->isMaximized());
        assert(sub->size() == origSize);
        assert(sub->pos() == QPoint(140, 110));

        // 7b. Minimized -> maximize restores from minimized and resets to original size
        sub->resize(760, 520);
        sub->showMinimized();
        QCoreApplication::processEvents();
        assert(sub->isMinimized());

        sub->showMaximized();
        QCoreApplication::processEvents();
        assert(!sub->isMinimized());
        assert(!sub->isMaximized());
        assert(sub->size() == origSize);

        // 7c. Persistent close/reopen keeps original size intact
        sub->resize(680, 480);
        sub->close();
        QCoreApplication::processEvents();
        content->show();
        sub->show();
        QCoreApplication::processEvents();
        assert(sub->size() == QSize(680, 480));
        sub->showMaximized();
        QCoreApplication::processEvents();
        assert(!sub->isMaximized());
        assert(sub->size() == origSize);

        // 7d. WorkspaceImageWindow retains standard maximize/restore behavior
        auto img = std::make_shared<GrayscaleImage>(64, 64);
        QMdiSubWindow* imgSub = area.addElementView("test_img", WorkspaceElement(img), /*visible=*/true);
        assert(imgSub != nullptr);
        QCoreApplication::processEvents();
        assert(imgSub->size() == QSize(800, 600));

        imgSub->showMaximized();
        QCoreApplication::processEvents();
        assert(imgSub->isMaximized());

        imgSub->showNormal();
        QCoreApplication::processEvents();
        assert(!imgSub->isMaximized());
        assert(imgSub->size() == QSize(800, 600));

        // 7e. 3-tier MDI Z-ordering: Algorithm > Informational > Image, with last-focused occlusion per tier
        auto img2 = std::make_shared<GrayscaleImage>(64, 64);
        QMdiSubWindow* imgSub2 = area.addElementView("test_img_2", WorkspaceElement(img2), /*visible=*/true);
        QMdiSubWindow* info1 = area.addSubWindow(new QWidget(), MdiLayer::Informational);
        QMdiSubWindow* info2 = area.addSubWindow(new QWidget(), MdiLayer::Informational);
        QMdiSubWindow* algo2 = area.addSubWindow(new QWidget(), MdiLayer::Algorithm);
        info1->resize(300, 200); info1->show();
        info2->resize(300, 200); info2->show();
        algo2->resize(300, 200); algo2->show();
        QCoreApplication::processEvents();

        auto zIndex = [&area](QMdiSubWindow* target) {
            const auto& kids = area.viewport()->children();
            for (int i = 0; i < kids.size(); ++i) {
                if (kids[i] == target) return i;
            }
            return -1;
        };
        auto checkTierOrder = [&]() {
            int maxImg  = std::max(zIndex(imgSub), zIndex(imgSub2));
            int minInfo = std::min(zIndex(info1), zIndex(info2));
            int maxInfo = std::max(zIndex(info1), zIndex(info2));
            int minAlgo = std::min(zIndex(sub), zIndex(algo2));
            assert(maxImg >= 0 && minInfo > maxImg && minAlgo > maxInfo);
        };

        checkTierOrder();

        // Focusing imgSub raises it over imgSub2, stays under Informational & Algorithm, keeps active focus
        area.setActiveSubWindow(imgSub);
        imgSub->raise();
        QCoreApplication::processEvents();
        checkTierOrder();
        assert(zIndex(imgSub) > zIndex(imgSub2));
        assert(area.activeSubWindow() == imgSub);

        // Focusing info1 raises it over info2, stays under Algorithm and preserves Image tier order
        area.setActiveSubWindow(info1);
        info1->raise();
        QCoreApplication::processEvents();
        checkTierOrder();
        assert(zIndex(info1) > zIndex(info2));
        assert(zIndex(imgSub) > zIndex(imgSub2));

        // Focusing sub (Algorithm) raises it over algo2 while preserving lower tiers
        area.setActiveSubWindow(sub);
        sub->raise();
        QCoreApplication::processEvents();
        checkTierOrder();
        assert(zIndex(sub) > zIndex(algo2));
        assert(zIndex(info1) > zIndex(info2));
        assert(zIndex(imgSub) > zIndex(imgSub2));

        // Maximizing an image keeps it below Informational & Algorithm tiers
        imgSub->showMaximized();
        QCoreApplication::processEvents();
        assert(imgSub->isMaximized());
        checkTierOrder();
        imgSub->showNormal();
        QCoreApplication::processEvents();

        // 7f. Minimized Image Tiles: 4-tier Z-order (Algorithm > Info > Tiles > Open Images),
        // non-black linear preview fallback, border snapping, and hierarchy/name arrangement
        auto linearImg = std::make_shared<GrayscaleImage>(64, 64);
        {
            float* d = linearImg->buffer()->data();
            for (int y = 0; y < 64; ++y) {
                for (int x = 0; x < 64; ++x) {
                    // Dim linear astro signal (median ~0.004, peak ~0.02)
                    d[y * 64 + x] = (x > 20 && x < 44 && y > 20 && y < 44) ? 0.02f : 0.004f;
                }
            }
        }
        QMdiSubWindow* linSub = area.addElementView("M31", WorkspaceElement(linearImg), /*visible=*/true);
        QMdiSubWindow* derivedSub = area.addElementView("M31_bge", WorkspaceElement(linearImg), /*visible=*/true);
        linSub->move(40, 50);
        linSub->resize(500, 400);
        QCoreApplication::processEvents();

        // Minimizing an image collapses it into a MinimizedImageTile (not Qt bottom bar)
        linSub->showMinimized();
        QCoreApplication::processEvents();
        assert(area.isElementTiled("M31"));
        assert(!linSub->isVisible());
        MinimizedImageTile* tileM31 = area.tileForElement("M31");
        assert(tileM31 != nullptr && tileM31->isVisible());

        // Non-black linear preview fallback check (never shown in stretched mode -> auto-stretched thumbnail)
        QImage thumbImg = tileM31->thumbnail().toImage();
        assert(!thumbImg.isNull());
        int maxThumbVal = 0;
        for (int y = 0; y < thumbImg.height(); ++y) {
            for (int x = 0; x < thumbImg.width(); ++x) {
                maxThumbVal = std::max(maxThumbVal, qRed(thumbImg.pixel(x, y)));
            }
        }
        assert(maxThumbVal > 40 && "Linear never-shown tile thumbnail should be auto-stretched, not black");

        // 4-tier Z-order check: Open Image < MinimizedImageTile < Informational < Algorithm
        auto widgetZ = [&area](QWidget* target) {
            const auto& kids = area.viewport()->children();
            for (int i = 0; i < kids.size(); ++i) {
                if (kids[i] == target) return i;
            }
            return -1;
        };
        assert(widgetZ(tileM31) > widgetZ(imgSub));
        assert(widgetZ(tileM31) > widgetZ(derivedSub));
        assert(widgetZ(tileM31) < widgetZ(info1));
        assert(widgetZ(tileM31) < widgetZ(sub));

        // Algorithm dialog still uses standard Qt minimization (not tiled)
        sub->showMinimized();
        QCoreApplication::processEvents();
        assert(sub->isMinimized());
        sub->showNormal();
        QCoreApplication::processEvents();

        // Minimize derived image and verify border snapping + arrange modes
        area.minimizeElementView("M31_bge");
        QCoreApplication::processEvents();
        MinimizedImageTile* tileDerived = area.tileForElement("M31_bge");
        assert(tileDerived != nullptr && tileDerived->isVisible());

        area.setSnapTilesEnabled(true);
        tileM31->move(100, 100);
        // Dragging tileDerived within 10px of tileM31's right border + 6px gap should snap cleanly
        QPoint snapped = area.computeSnappedTilePosition(
            tileDerived, QPoint(100 + MinimizedImageTile::kTileWidth + 9, 103), /*bypassSnap=*/false);
        assert(snapped.x() == 100 + MinimizedImageTile::kTileWidth + 6);
        assert(snapped.y() == 100);
        area.clearTileSnapGuides();

        // Arrange by hierarchy places M31 and M31_bge on the same lineage row
        area.arrangeMinimizedTiles(TileArrangeMode::ByHierarchy);
        assert(tileM31->y() == tileDerived->y());
        assert(tileM31->x() < tileDerived->x());

        // Restore M31 returns it to saved geometry and hides the tile
        area.restoreElementView("M31");
        QCoreApplication::processEvents();
        assert(!area.isElementTiled("M31"));
        assert(linSub->isVisible());
        assert(linSub->size() == QSize(500, 400));

        // Minimize all / restore all
        area.minimizeAllImages();
        QCoreApplication::processEvents();
        assert(area.isElementTiled("M31") && area.isElementTiled("test_img"));
        area.restoreAllImages();
        QCoreApplication::processEvents();
        assert(!area.isElementTiled("M31") && !area.isElementTiled("test_img"));

        // 7g. ToolbarManager & ToolbarIconHelper starter toolbars + JSON persistence
        {
            QMainWindow dummyWin;
            ToolbarManager tbMgr(&dummyWin);
            QString tbJsonPath = QString::fromStdString((tmpRoot / "test_toolbars.json").string());
            tbMgr.load(tbJsonPath);
            assert(tbMgr.specs().size() == 3);
            assert(tbMgr.specs()[0].id == "file_image");
            assert(tbMgr.specs()[1].id == "preprocessing");
            assert(tbMgr.specs()[2].id == "postprocessing");

            // Pin a preset with custom badge text/color and verify save/reload roundtrip
            tbMgr.pinPresetToToolbar("algorithm", "Stretching", "MyGHS", "postprocessing");
            auto specs = tbMgr.specs();
            specs[2].items.last().badgeText = "GHS";
            specs[2].items.last().badgeColor = "#d84315";
            tbMgr.setSpecs(specs);
            tbMgr.save(tbJsonPath);

            QMainWindow dummyWin2;
            ToolbarManager tbMgr2(&dummyWin2);
            tbMgr2.load(tbJsonPath);
            assert(tbMgr2.specs().size() == 3);
            const auto& pinned = tbMgr2.specs()[2].items.last();
            assert(pinned.targetId == "Stretching");
            assert(pinned.presetName == "MyGHS");
            assert(pinned.badgeText == "GHS");
            assert(pinned.badgeColor == "#d84315");

            QIcon ic = ToolbarIconHelper::buildIcon("stretching", "GHS", QColor("#d84315"));
            assert(!ic.pixmap(24, 24).isNull());
            QIcon monoIc = ToolbarIconHelper::buildIcon("monogram", "HOO", QColor("#00acc1"));
            assert(!monoIc.pixmap(24, 24).isNull());
        }

        std::cout << "PASSED" << std::endl;
    }

    std::filesystem::remove_all(tmpRoot, ec);

    std::cout << "========================================" << std::endl;
    std::cout << "All End-to-End UI Workflow Tests PASSED!" << std::endl;
    std::cout << "========================================" << std::endl;
    return 0;
}
