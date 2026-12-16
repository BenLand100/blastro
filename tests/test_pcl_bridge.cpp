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


#include "tests/TestCommon.h"
#include "pcl/PCLBridge.h"
#include "pcl/PCLStubs.h"
#include <QApplication>
#include <QWidget>
#include <QFont>

using namespace blastro;

void testPCLUIBridge() {
    std::cout << "Running PCL UI Bridge Test..." << std::endl;
    blastro::initPCLStubs();
    blastro::PCLBridge bridge;

    // 1. Font tests
    void* pSetFontWeight = blastro::getPCLStub("Font/SetFontWeight");
    assert(pSetFontWeight != nullptr);

    typedef void* (*CreateFontFn)(void*, const char16_t*, double);
    typedef void (*SetWeightFn)(void*, int32_t);
    typedef int32_t (*GetWeightFn)(void*);
    typedef int32_t (*GetHeightFn)(void*);

    CreateFontFn createFont = (CreateFontFn)blastro::getPCLStub("Font/CreateFontByFace");
    SetWeightFn setWeight = (SetWeightFn)blastro::getPCLStub("Font/SetFontWeight");
    GetWeightFn getWeight = (GetWeightFn)blastro::getPCLStub("Font/GetFontWeight");
    GetHeightFn getHeight = (GetHeightFn)blastro::getPCLStub("Font/GetFontHeight");

    assert(createFont != nullptr);
    assert(setWeight != nullptr);
    assert(getWeight != nullptr);
    assert(getHeight != nullptr);

    std::u16string fontName = u"SansSerif";
    void* fontHandle = createFont(nullptr, fontName.c_str(), 12.0);
    assert(fontHandle != nullptr);

    setWeight(fontHandle, 75);
    int32_t weight = getWeight(fontHandle);
    assert(weight == 75);

    int32_t h = getHeight(fontHandle);
    assert(h > 0);

    delete static_cast<QFont*>(fontHandle);

    // 2. Control/ functions test
    typedef void* (*CreateControlFn)(void*, void*, void*, uint32_t);
    typedef void (*SetVisibleFn)(void*, bool);
    typedef bool (*GetVisibleFn)(void*);
    typedef void (*SetEnabledFn)(void*, bool);
    typedef bool (*GetEnabledFn)(void*);

    CreateControlFn createCtrl = (CreateControlFn)blastro::getPCLStub("Control/CreateControl");
    SetVisibleFn setVisible = (SetVisibleFn)blastro::getPCLStub("Control/SetControlVisible");
    GetVisibleFn getVisible = (GetVisibleFn)blastro::getPCLStub("Control/GetControlVisible");
    SetEnabledFn setEnabled = (SetEnabledFn)blastro::getPCLStub("Control/SetControlEnabled");
    GetEnabledFn getEnabled = (GetEnabledFn)blastro::getPCLStub("Control/GetControlEnabled");

    assert(createCtrl != nullptr);
    assert(setVisible != nullptr);
    assert(getVisible != nullptr);
    assert(setEnabled != nullptr);
    assert(getEnabled != nullptr);

    void* ctrlHandle = createCtrl(nullptr, nullptr, nullptr, 0);
    assert(ctrlHandle != nullptr);

    setVisible(ctrlHandle, true);
    assert(getVisible(ctrlHandle) == true);

    setEnabled(ctrlHandle, false);
    assert(getEnabled(ctrlHandle) == false);

    delete static_cast<QWidget*>(ctrlHandle);

    // 3. Class A Container tests (Frame, TabBox)
    typedef void* (*CreateFrameFn)(void*, void*, void*, uint32_t);
    typedef void (*SetFrameStyleFn)(void*, int32_t);
    typedef int32_t (*GetFrameStyleFn)(void*);

    CreateFrameFn createFrame = (CreateFrameFn)blastro::getPCLStub("Frame/CreateFrame");
    SetFrameStyleFn setFrameStyle = (SetFrameStyleFn)blastro::getPCLStub("Frame/SetFrameStyle");
    GetFrameStyleFn getFrameStyle = (GetFrameStyleFn)blastro::getPCLStub("Frame/GetFrameStyle");

    assert(createFrame != nullptr);
    assert(setFrameStyle != nullptr);
    assert(getFrameStyle != nullptr);

    void* frameHandle = createFrame(nullptr, nullptr, nullptr, 0);
    assert(frameHandle != nullptr);
    setFrameStyle(frameHandle, 1);
    assert(getFrameStyle(frameHandle) == 1);
    delete static_cast<QWidget*>(frameHandle);

    // 4. Class B Interactive Widget tests (Label, SpinBox, Slider, ComboBox)
    typedef void* (*CreateLabelFn)(void*, void*, const char16_t*, void*, uint32_t);
    typedef bool (*GetLabelTextFn)(void*, char16_t*, size_t*);
    typedef void (*SetLabelWordWrapFn)(void*, bool);
    typedef bool (*GetLabelWordWrapFn)(void*);

    CreateLabelFn createLabel = (CreateLabelFn)blastro::getPCLStub("Label/CreateLabel");
    GetLabelTextFn getLabelText = (GetLabelTextFn)blastro::getPCLStub("Label/GetLabelText");
    SetLabelWordWrapFn setWordWrap = (SetLabelWordWrapFn)blastro::getPCLStub("Label/SetLabelWordWrappingEnabled");
    GetLabelWordWrapFn getWordWrap = (GetLabelWordWrapFn)blastro::getPCLStub("Label/GetLabelWordWrappingEnabled");

    assert(createLabel != nullptr);
    assert(getLabelText != nullptr);
    assert(setWordWrap != nullptr);
    assert(getWordWrap != nullptr);

    std::u16string labelStr = u"Test Label";
    void* labelHandle = createLabel(nullptr, nullptr, labelStr.c_str(), nullptr, 0);
    assert(labelHandle != nullptr);

    char16_t textBuf[64] = {0};
    size_t textLen = 63;
    bool ok = getLabelText(labelHandle, textBuf, &textLen);
    assert(ok == true);
    assert(std::u16string(textBuf) == labelStr);

    setWordWrap(labelHandle, true);
    assert(getWordWrap(labelHandle) == true);

    delete static_cast<QWidget*>(labelHandle);

    std::cout << "[+] PCL UI Bridge Test PASSED." << std::endl << std::endl;
}


int main(int argc, char** argv) {
    qputenv("QT_QPA_PLATFORM", "offscreen");
    QApplication app(argc, argv);
    blastro_test::installSilentMessageHandler();

    std::cout << "========================================" << std::endl;
    std::cout << "Starting PCL UI Bridge Tests..." << std::endl;
    std::cout << "========================================" << std::endl << std::endl;

    RUN_TEST(testPCLUIBridge);

    std::cout << "========================================" << std::endl;
    std::cout << "All PCL UI Bridge Tests PASSED!" << std::endl;
    std::cout << "========================================" << std::endl;
    return 0;
}
