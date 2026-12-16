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
#include <QApplication>
#include <QCheckBox>
#include <QComboBox>
#include <QDialog>
#include <QFileDialog>
#include <QFont>
#include <QFontMetrics>
#include <QFrame>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QProgressDialog>
#include <QPushButton>
#include <QRadioButton>
#include <QScrollArea>
#include <QSlider>
#include <QSpinBox>
#include <QStyle>
#include <QTabWidget>
#include <QTextEdit>
#include <QToolButton>
#include <QTreeWidget>
#include <QTreeWidgetItem>
#include <QVBoxLayout>
#include <QValidator>
#include <algorithm>
#include <cstring>
#include <iostream>

namespace blastro {

// ----------------------------------------------------------------------------
// Mock UI Controls & layouts C-API
// ----------------------------------------------------------------------------

static control_handle mock_CreateControl(api_handle /*hModule*/, api_handle client,
                                         control_handle parent, uint32 /*flags*/) {
  QWidget *parentWidget = reinterpret_cast<QWidget *>(parent);
  QWidget *w = new QWidget(parentWidget);
  control_handle ch = reinterpret_cast<control_handle>(w);
  if (client)
    g_widgetToClient[ch] = client;
  else
    g_widgetToClient[ch] = ch; // Fallback mapping widget handle to itself if client is null
  std::cout << "[PCL Bridge] CreateControl: widget = " << w << " client = " << client << " parent = " << parentWidget << std::endl;
  if (!parentWidget) {
    qDebug() << "[PCL Bridge] Detected top-level control creation. Associating "
                "with pending interface.";
    for (const auto &pair : g_interfaces) {
      std::string id = pair.second.id.toStdString();
      if (g_interfaceControls.find(id) == g_interfaceControls.end()) {
        g_interfaceControls[id] = reinterpret_cast<control_handle>(w);
        qDebug() << "[PCL Bridge] Associated top-level control" << w
                 << "with interface ID:" << pair.second.id;
        break;
      }
    }
  }
  return ch;
}

static void mock_SetControlParent(control_handle h, control_handle parent) {
  QWidget *w = reinterpret_cast<QWidget *>(h);
  QWidget *p = reinterpret_cast<QWidget *>(parent);
  qDebug() << "[PCL Bridge] SetControlParent:" << w << "parent =" << p;
  if (w) {
    w->setParent(p);
  }
}

static void mock_SetControlSizer(control_handle h, sizer_handle s) {
  QWidget *w = reinterpret_cast<QWidget *>(h);
  QLayout *lay = reinterpret_cast<QLayout *>(s);
  qDebug() << "[PCL Bridge] SetControlSizer:" << w << "layout =" << lay;
  if (w && lay) {
    w->setLayout(lay);
    if (w->property("pcl_wants_fixed_size").toBool()) {
      // Clear the temporary hard-coded lock
      w->setMinimumSize(0, 0);
      w->setMaximumSize(16777215, 16777215);
      // Switch to layout-driven fixed size
      lay->setSizeConstraint(QLayout::SetFixedSize);
      w->setProperty("pcl_wants_fixed_size", QVariant());
    }
  }
}

static void mock_SetControlMinSize(control_handle h, int32 w, int32 h_size) {
  QWidget *widget = reinterpret_cast<QWidget *>(h);
  qDebug() << "[PCL Bridge] SetControlMinSize:" << widget << "width =" << w
           << "height =" << h_size;
  if (widget) {
    if (w >= 0 && h_size >= 0) {
      widget->setMinimumSize(w, h_size);
    } else if (w >= 0) {
      widget->setMinimumWidth(w);
    } else if (h_size >= 0) {
      widget->setMinimumHeight(h_size);
    }
  }
}

static void mock_SetControlMaxSize(control_handle h, int32 w, int32 h_size) {
  QWidget *widget = reinterpret_cast<QWidget *>(h);
  qDebug() << "[PCL Bridge] SetControlMaxSize:" << widget << "width =" << w
           << "height =" << h_size;
  if (widget) {
    if (w <= 0 || w > 16777215) w = 16777215; // Unbounded or cap to Qt's max
    if (h_size <= 0 || h_size > 16777215) h_size = 16777215;

    widget->setMaximumSize(w, h_size);
  }
}

static void mock_AdjustControlToContents(control_handle h) {
  QWidget *widget = reinterpret_cast<QWidget *>(h);
  qDebug() << "[PCL Bridge] AdjustControlToContents:" << widget;
  if (widget) {
    widget->updateGeometry();
    if (widget->layout()) {
      widget->layout()->activate();
      widget->layout()->update();
    }
    
    bool layoutHasFixedSize = widget->layout() && widget->layout()->sizeConstraint() == QLayout::SetFixedSize;

    bool wasFixed = !layoutHasFixedSize && (widget->minimumSize() == widget->maximumSize()) &&
                    (widget->minimumWidth() > 0) &&
                    (widget->minimumWidth() < 16777215);

    if (wasFixed) {
        widget->setMinimumSize(0, 0);
        widget->setMaximumSize(16777215, 16777215);
    }

    widget->adjustSize();

    if (wasFixed) {
        widget->setFixedSize(widget->size());
    }
  }
}

static control_handle mock_CreateDialog(api_handle /*hModule*/, api_handle client,
                                        control_handle parent, uint32 /*flags*/) {
  QWidget *parentWidget = reinterpret_cast<QWidget *>(parent);
  QDialog *dlg = new QDialog(parentWidget);
  control_handle ch = reinterpret_cast<control_handle>(dlg);
  if (client)
    g_widgetToClient[ch] = client;
  qDebug() << "[PCL Bridge] CreateDialog: client =" << client
           << "parent =" << parentWidget << "-> QDialog =" << dlg;
  if (!parentWidget) {
    qDebug() << "[PCL Bridge] Detected top-level dialog creation. Associating "
                "with pending interface.";
    for (const auto &pair : g_interfaces) {
      std::string id = pair.second.id.toStdString();
      if (g_interfaceControls.find(id) == g_interfaceControls.end()) {
        g_interfaceControls[id] = reinterpret_cast<control_handle>(dlg);
        qDebug() << "[PCL Bridge] Associated top-level dialog" << dlg
                 << "with interface ID:" << pair.second.id;
        break;
      }
    }
  }
  return ch;
}

static sizer_handle mock_CreateSizer(api_handle /*hModule*/, api_bool vertical) {
  QLayout *lay = nullptr;
  if (vertical) {
    lay = new QVBoxLayout();
  } else {
    lay = new QHBoxLayout();
  }
  qDebug() << "[PCL Bridge] CreateSizer: vertical =" << (bool)vertical
           << "-> QLayout =" << lay;
  return reinterpret_cast<sizer_handle>(lay);
}

static void mock_InsertSizerControl(sizer_handle s, int32 index,
                                    control_handle c, int32 stretch,
                                    int32 /*alignment*/) {
  QBoxLayout *lay = reinterpret_cast<QBoxLayout *>(s);
  QWidget *w = reinterpret_cast<QWidget *>(c);
  qDebug() << "[PCL Bridge] InsertSizerControl: layout =" << lay
           << "widget =" << w << "index =" << index;
  if (lay && w) {
    if (index < 0) {
      lay->addWidget(w, stretch);
    } else {
      lay->insertWidget(index, w, stretch);
    }
  }
}

static void mock_InsertSizer(sizer_handle s, int32 index,
                             sizer_handle childSizer, int32 stretch) {
  QBoxLayout *lay = reinterpret_cast<QBoxLayout *>(s);
  QLayout *childLay = reinterpret_cast<QLayout *>(childSizer);
  qDebug() << "[PCL Bridge] InsertSizer: layout =" << lay
           << "child layout =" << childLay << "index =" << index;
  if (lay && childLay) {
    if (index < 0) {
      lay->addLayout(childLay, stretch);
    } else {
      lay->insertLayout(index, childLay, stretch);
    }
  }
}

static void mock_InsertSizerSpacing(sizer_handle s, int32 index, int32 size) {
  QBoxLayout *lay = reinterpret_cast<QBoxLayout *>(s);
  qDebug() << "[PCL Bridge] InsertSizerSpacing: layout =" << lay
           << "size =" << size;
  if (lay) {
    if (index < 0) {
      lay->addSpacing(size);
    } else {
      lay->insertSpacing(index, size);
    }
  }
}

static void mock_InsertSizerStretch(sizer_handle s, int32 index,
                                    int32 stretch) {
  QBoxLayout *lay = reinterpret_cast<QBoxLayout *>(s);
  qDebug() << "[PCL Bridge] InsertSizerStretch: layout =" << lay
           << "stretch =" << stretch;
  if (lay) {
    if (index < 0) {
      lay->addStretch(stretch);
    } else {
      lay->insertStretch(index, stretch);
    }
  }
}

static void mock_SetSizerMargin(sizer_handle s, int32 margin) {
  QLayout *lay = reinterpret_cast<QLayout *>(s);
  qDebug() << "[PCL Bridge] SetSizerMargin: layout =" << lay
           << "margin =" << margin;
  if (lay) {
    lay->setContentsMargins(margin, margin, margin, margin);
  }
}

static void mock_SetSizerSpacing(sizer_handle s, int32 spacing) {
  QBoxLayout *lay = reinterpret_cast<QBoxLayout *>(s);
  qDebug() << "[PCL Bridge] SetSizerSpacing: layout =" << lay
           << "spacing =" << spacing;
  if (lay) {
    lay->setSpacing(spacing);
  }
}

static control_handle mock_CreateGroupBox(api_handle /*hModule*/, api_handle client,
                                          const char16_type *title,
                                          control_handle parent, uint32 /*flags*/) {
  QWidget *parentWidget = reinterpret_cast<QWidget *>(parent);
  QGroupBox *gb = new QGroupBox(parentWidget);
  if (title) {
    gb->setTitle(QString::fromUtf16(reinterpret_cast<const char16_t *>(title)));
  }
  control_handle ch = reinterpret_cast<control_handle>(gb);
  if (client)
    g_widgetToClient[ch] = client;
  qDebug() << "[PCL Bridge] CreateGroupBox: client =" << client
           << "title =" << gb->title() << "-> QGroupBox =" << gb;
  return ch;
}

static control_handle
mock_CreatePushButton(api_handle /*hModule*/, api_handle client,
                      const char16_type *text, const_bitmap_handle /*bitmap*/,
                      control_handle parent, uint32 /*flags*/) {
  QWidget *parentWidget = reinterpret_cast<QWidget *>(parent);
  QPushButton *btn = new QPushButton(parentWidget);
  if (text) {
    btn->setText(QString::fromUtf16(reinterpret_cast<const char16_t *>(text)));
  }
  control_handle ch = reinterpret_cast<control_handle>(btn);
  if (client)
    g_widgetToClient[ch] = client;
  qDebug() << "[PCL Bridge] CreatePushButton: client =" << client
           << "text =" << btn->text() << "-> QPushButton =" << btn;
  return ch;
}


static control_handle
mock_CreateToolButton(api_handle /*hModule*/, api_handle client,
                      const char16_type *text, const_bitmap_handle /*bitmap*/,
                      api_bool checkable, control_handle parent, uint32 /*flags*/) {
  QWidget *parentWidget = reinterpret_cast<QWidget *>(parent);
  ::QToolButton *btn = new ::QToolButton(parentWidget);
  if (text) {
    btn->setText(QString::fromUtf16(reinterpret_cast<const char16_t *>(text)));
  }
  btn->setCheckable(checkable);
  control_handle ch = reinterpret_cast<control_handle>(btn);
  if (client)
    g_widgetToClient[ch] = client;
  qDebug() << "[PCL Bridge] CreateToolButton: client =" << client
           << "text =" << btn->text() << "checkable =" << (bool)checkable
           << "-> QToolButton =" << btn;
  return ch;
}

static void mock_SetToolButtonCheckable(control_handle h, api_bool checkable) {
  ::QToolButton *btn = reinterpret_cast<::QToolButton *>(h);
  qDebug() << "[PCL Bridge] SetToolButtonCheckable:" << btn
           << "checkable =" << (bool)checkable;
  if (btn) {
    btn->setCheckable(checkable);
  }
}

static api_bool mock_GetToolButtonCheckable(const_control_handle h) {
  const ::QToolButton *btn = reinterpret_cast<const ::QToolButton *>(h);
  return btn ? btn->isCheckable() : false;
}

static control_handle mock_CreateCheckBox(api_handle /*hModule*/, api_handle client,
                                          const char16_type *text,
                                          control_handle parent, uint32 /*flags*/) {
  QWidget *parentWidget = reinterpret_cast<QWidget *>(parent);
  QCheckBox *cb = new QCheckBox(parentWidget);
  if (text) {
    cb->setText(QString::fromUtf16(reinterpret_cast<const char16_t *>(text)));
  }
  control_handle ch = reinterpret_cast<control_handle>(cb);
  if (client)
    g_widgetToClient[ch] = client;
  qDebug() << "[PCL Bridge] CreateCheckBox: client =" << client
           << "text =" << cb->text() << "-> QCheckBox =" << cb;
  return ch;
}

static void mock_SetButtonText(control_handle h, const char16_type *text) {
  QAbstractButton *btn = reinterpret_cast<QAbstractButton *>(h);
  QString str =
      text ? QString::fromUtf16(reinterpret_cast<const char16_t *>(text))
           : QString();
  qDebug() << "[PCL Bridge] SetButtonText:" << btn << "text =" << str;
  if (btn) {
    btn->setText(str);
  }
}

static control_handle mock_CreateComboBox(api_handle /*hModule*/, api_handle client,
                                          control_handle parent, uint32 /*flags*/) {
  QWidget *parentWidget = reinterpret_cast<QWidget *>(parent);
  QComboBox *cb = new QComboBox(parentWidget);
  control_handle ch = reinterpret_cast<control_handle>(cb);
  if (client)
    g_widgetToClient[ch] = client;
  qDebug() << "[PCL Bridge] CreateComboBox: client =" << client
           << "parent =" << parentWidget << "-> QComboBox =" << cb;
  return ch;
}

static void mock_InsertComboBoxItem(control_handle h, int32 index,
                                    const char16_type *text,
                                    const_bitmap_handle /*bitmap*/) {
  QComboBox *cb = reinterpret_cast<QComboBox *>(h);
  QString str =
      text ? QString::fromUtf16(reinterpret_cast<const char16_t *>(text))
           : QString();
  qDebug() << "[PCL Bridge] InsertComboBoxItem:" << cb << "index =" << index
           << "text =" << str;
  if (cb) {
    cb->insertItem(index, str);
  }
}

static void mock_ClearComboBox(control_handle h) {
  QComboBox *cb = reinterpret_cast<QComboBox *>(h);
  qDebug() << "[PCL Bridge] ClearComboBox:" << cb;
  if (cb) {
    cb->clear();
  }
}

static void mock_SetComboBoxCurrentItem(control_handle h, int32 index) {
  QComboBox *cb = reinterpret_cast<QComboBox *>(h);
  qDebug() << "[PCL Bridge] SetComboBoxCurrentItem:" << cb
           << "index =" << index;
  if (cb) {
    cb->setCurrentIndex(index);
  }
}

static int32 mock_GetComboBoxCurrentItem(const_control_handle h) {
  const QComboBox *cb = reinterpret_cast<const QComboBox *>(h);
  int32 idx = cb ? cb->currentIndex() : -1;
  qDebug() << "[PCL Bridge] GetComboBoxCurrentItem:" << cb << "->" << idx;
  return idx;
}

static control_handle mock_CreateSpinBox(api_handle /*hModule*/, api_handle client,
                                         control_handle parent, uint32 /*flags*/) {
  QWidget *parentWidget = reinterpret_cast<QWidget *>(parent);
  QSpinBox *sb = new QSpinBox(parentWidget);
  control_handle ch = reinterpret_cast<control_handle>(sb);
  if (client)
    g_widgetToClient[ch] = client;
  qDebug() << "[PCL Bridge] CreateSpinBox: client =" << client
           << "parent =" << parentWidget << "-> QSpinBox =" << sb;
  return ch;
}

static void mock_SetSpinBoxRange(control_handle h, int32 minVal, int32 maxVal) {
  QSpinBox *sb = reinterpret_cast<QSpinBox *>(h);
  qDebug() << "[PCL Bridge] SetSpinBoxRange:" << sb << "range = [" << minVal
           << "," << maxVal << "]";
  if (sb) {
    sb->setRange(minVal, maxVal);
  }
}

static void mock_GetSpinBoxRange(const_control_handle h, int32 *minVal, int32 *maxVal) {
  const QSpinBox *sb = reinterpret_cast<const QSpinBox *>(h);
  if (sb) {
    if (minVal) *minVal = sb->minimum();
    if (maxVal) *maxVal = sb->maximum();
  }
}

static void mock_SetSpinBoxValue(control_handle h, int32 val) {
  QSpinBox *sb = reinterpret_cast<QSpinBox *>(h);
  qDebug() << "[PCL Bridge] SetSpinBoxValue:" << sb << "value =" << val;
  if (sb) {
    sb->setValue(val);
  }
}

static int32 mock_GetSpinBoxValue(const_control_handle h) {
  const QSpinBox *sb = reinterpret_cast<const QSpinBox *>(h);
  int32 val = sb ? sb->value() : 0;
  qDebug() << "[PCL Bridge] GetSpinBoxValue:" << sb << "->" << val;
  return val;
}

static control_handle mock_CreateLabel(api_handle /*hModule*/, api_handle client,
                                       const char16_type *text,
                                       control_handle parent, uint32 /*flags*/) {
  QWidget *parentWidget = reinterpret_cast<QWidget *>(parent);
  QLabel *lbl = new QLabel(parentWidget);
  lbl->setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Fixed);
  if (text) {
    lbl->setText(QString::fromUtf16(reinterpret_cast<const char16_t *>(text)));
  }
  control_handle ch = reinterpret_cast<control_handle>(lbl);
  if (client)
    g_widgetToClient[ch] = client;
  qDebug() << "[PCL Bridge] CreateLabel: client =" << client
           << "text =" << lbl->text() << "-> QLabel =" << lbl;
  return ch;
}

static void mock_SetLabelText(control_handle h, const char16_type *text) {
  QLabel *lbl = reinterpret_cast<QLabel *>(h);
  QString str =
      text ? QString::fromUtf16(reinterpret_cast<const char16_t *>(text))
           : QString();
  qDebug() << "[PCL Bridge] SetLabelText:" << lbl << "text =" << str;
  if (lbl) {
    lbl->setText(str);
  }
}

static api_bool mock_GetLabelText(const_control_handle h, char16_type *text, size_type *len) {
  const QLabel *lbl = reinterpret_cast<const QLabel *>(h);
  return copyStringToChar16(lbl ? lbl->text() : QString(), text, len);
}

static void mock_SetLabelWordWrappingEnabled(control_handle h, api_bool enable) {
  QLabel *lbl = reinterpret_cast<QLabel *>(h);
  qDebug() << "[PCL Bridge] SetLabelWordWrappingEnabled:" << lbl << "enable =" << (bool)enable;
  if (lbl) {
    lbl->setWordWrap(enable);
  }
}

static api_bool mock_GetLabelWordWrappingEnabled(const_control_handle h) {
  const QLabel *lbl = reinterpret_cast<const QLabel *>(h);
  return lbl ? lbl->wordWrap() : false;
}

static int32 mock_GetLabelMargin(const_control_handle h) {
  const QLabel *lbl = reinterpret_cast<const QLabel *>(h);
  return lbl ? lbl->margin() : 0;
}

static void mock_SetLabelMargin(control_handle h, int32 margin) {
  QLabel *lbl = reinterpret_cast<QLabel *>(h);
  if (lbl) {
    lbl->setMargin(margin);
  }
}

static api_bool mock_GetLabelRichTextEnabled(const_control_handle h) {
  const QLabel *lbl = reinterpret_cast<const QLabel *>(h);
  return lbl ? (lbl->textFormat() == Qt::RichText) : false;
}

static void mock_SetLabelRichTextEnabled(control_handle h, api_bool enable) {
  QLabel *lbl = reinterpret_cast<QLabel *>(h);
  if (lbl) {
    lbl->setTextFormat(enable ? Qt::RichText : Qt::PlainText);
  }
}

static control_handle mock_CreateSlider(api_handle /*hModule*/, api_handle client,
                                        api_bool vertical,
                                        control_handle parent, uint32 /*flags*/) {
  QWidget *parentWidget = reinterpret_cast<QWidget *>(parent);
  QSlider *sl =
      new QSlider(vertical ? Qt::Vertical : Qt::Horizontal, parentWidget);
  control_handle ch = reinterpret_cast<control_handle>(sl);
  if (client)
    g_widgetToClient[ch] = client;
  qDebug() << "[PCL Bridge] CreateSlider: client =" << client
           << "vertical =" << (bool)vertical << "-> QSlider =" << sl;
  return ch;
}

static control_handle mock_CreateEdit(api_handle /*hModule*/, api_handle client,
                                      const char16_type *text,
                                      control_handle parent, uint32 /*flags*/) {
  QWidget *parentWidget = reinterpret_cast<QWidget *>(parent);
  QLineEdit *edit = new QLineEdit(parentWidget);
  if (text) {
    edit->setText(QString::fromUtf16(reinterpret_cast<const char16_t *>(text)));
  }
  control_handle ch = reinterpret_cast<control_handle>(edit);
  if (client)
    g_widgetToClient[ch] = client;
  qDebug() << "[PCL Bridge] CreateEdit: client =" << client
           << "parent =" << parentWidget << "text =" << edit->text()
           << "-> QLineEdit =" << edit;
  return ch;
}

static api_bool mock_GetEditText(const_control_handle h, char16_type *text,
                                 pcl::size_type *length) {
  const QLineEdit *edit = reinterpret_cast<const QLineEdit *>(h);
  QString str = edit ? edit->text() : QString();
  qDebug() << "[PCL Bridge] GetEditText:" << edit << "->" << str;
  if (!length)
    return false;
  if (!text) {
    *length = str.length();
    return true;
  }
  pcl::size_type copyLen = std::min(*length, (pcl::size_type)str.length());
  std::memcpy(text, str.utf16(), copyLen * sizeof(char16_t));
  text[copyLen] = 0;
  *length = copyLen;
  return true;
}

static void mock_SetEditText(control_handle h, const char16_type *text) {
  QLineEdit *edit = reinterpret_cast<QLineEdit *>(h);
  QString str =
      text ? QString::fromUtf16(reinterpret_cast<const char16_t *>(text))
           : QString();
  qDebug() << "[PCL Bridge] SetEditText:" << edit << "text =" << str;
  if (edit) {
    edit->setText(str);
  }
}

static api_bool mock_GetEditReadOnly(const_control_handle h) {
  const QLineEdit *edit = reinterpret_cast<const QLineEdit *>(h);
  return edit ? edit->isReadOnly() : false;
}

static int32 mock_GetEditCaretPosition(const_control_handle h) {
  const QLineEdit *edit = reinterpret_cast<const QLineEdit *>(h);
  return edit ? edit->cursorPosition() : 0;
}

static void mock_SetEditReadOnly(control_handle h, api_bool readOnly) {
  QLineEdit *edit = reinterpret_cast<QLineEdit *>(h);
  qDebug() << "[PCL Bridge] SetEditReadOnly:" << edit
           << "readOnly =" << (bool)readOnly;
  if (edit) {
    edit->setReadOnly(readOnly);
  }
}

static pcl::size_type mock_GetUIObjectRefCount(const_api_handle h) {
  return h ? 1 : 0;
}


static api_bool mock_GetSizerDisplayPixelRatio(const_sizer_handle h,
                                               double *ratio) {
  qDebug() << "[PCL Bridge] GetSizerDisplayPixelRatio:" << h;
  if (ratio) {
    *ratio = 1.0;
  }
  return true;
}

static api_bool mock_AttachToUIObject(api_handle /*hModule*/,
                                      api_handle hUIObject) {
  qDebug() << "[PCL Bridge] AttachToUIObject: UIObject =" << hUIObject;
  return true;
}

static api_bool mock_DetachFromUIObject(api_handle /*hModule*/,
                                        api_handle hUIObject) {
  qDebug() << "[PCL Bridge] DetachFromUIObject: UIObject =" << hUIObject;
  g_widgetToClient.erase(reinterpret_cast<control_handle>(hUIObject));
  return true;
}

static void mock_SetLabelAlignment(control_handle h, int32 align) {
  QLabel *lbl = reinterpret_cast<QLabel *>(h);
  qDebug() << "[PCL Bridge] SetLabelAlignment:" << lbl << "align =" << align;
  if (lbl) {
    Qt::Alignment qtAlign = Qt::AlignLeft | Qt::AlignVCenter;
    if (align == 1)
      qtAlign = Qt::AlignCenter;
    else if (align == 2)
      qtAlign = Qt::AlignRight | Qt::AlignVCenter;
    lbl->setAlignment(qtAlign);
  }
}

static void getWidgetAndClientForHandle(control_handle h, QWidget *&outWidget, api_handle &outClient) {
  outWidget = nullptr;
  outClient = nullptr;

  // 1. Check if h is an interface handle (hInterface)
  auto intIt = g_interfaces.find(reinterpret_cast<meta_interface_handle>(h));
  if (intIt != g_interfaces.end()) {
    std::string idStr = intIt->second.id.toStdString();
    auto ctrlIt = g_interfaceControls.find(idStr);
    if (ctrlIt != g_interfaceControls.end()) {
      outWidget = reinterpret_cast<QWidget *>(ctrlIt->second);
    }
    outClient = h;
    return;
  }

  // 2. Check if h is a Qt widget handle in g_widgetToClient
  auto clientIt = g_widgetToClient.find(h);
  if (clientIt != g_widgetToClient.end()) {
    outWidget = reinterpret_cast<QWidget *>(h);
    outClient = clientIt->second;
    return;
  }

  // 3. Check if h is a PCL client object pointer in g_widgetToClient
  for (const auto &pair : g_widgetToClient) {
    if (pair.second == h) {
      outWidget = reinterpret_cast<QWidget *>(pair.first);
      return;
    }
  }

  // 4. Check if h is a top-level widget in g_interfaceControls
  for (const auto &pair : g_interfaceControls) {
    if (pair.second == h) {
      outWidget = reinterpret_cast<QWidget *>(h);
      for (const auto &intPair : g_interfaces) {
        if (intPair.second.id.toStdString() == pair.first) {
          outClient = const_cast<api_handle>(intPair.first);
          return;
        }
      }
    }
  }

  // 5. Fallback if h is a raw QWidget
  outWidget = reinterpret_cast<QWidget *>(h);
  outClient = nullptr;
}

class PCLEventFilter : public QObject {
public:
    PCLEventFilter(QObject* parent = nullptr) : QObject(parent) {}
    bool eventFilter(QObject* obj, QEvent* event) override {
        if (event->type() == QEvent::Show) {
            void* routinePtr = obj->property("showRoutine").value<void*>();
            if (routinePtr) {
                auto routine = reinterpret_cast<pcl::control_event_routine>(routinePtr);
                void* receiver = obj->property("showReceiver").value<void*>();
                api_handle sender = obj->property("pclSender").value<api_handle>();
                if (sender) {
                    std::cout << "[PCL Bridge] Queueing ShowEventRoutine for obj = " << obj << " sender = " << sender << std::endl;
                    QMetaObject::invokeMethod(this, [=]() {
                        routine(sender, receiver);
                        QWidget *w = qobject_cast<QWidget *>(obj);
                        if (w) {
                            w->updateGeometry();
                            if (w->layout()) {
                                w->layout()->activate();
                                w->layout()->update();
                            }
                            w->adjustSize();
                        }
                    }, Qt::QueuedConnection);
                } else {
                    std::cout << "[PCL Bridge] PCLEventFilter Show: Skipping event for " << obj << " because pclSender is null/unregistered" << std::endl;
                }
            }
        } else if (event->type() == QEvent::Hide) {
            void* routinePtr = obj->property("hideRoutine").value<void*>();
            if (routinePtr) {
                auto routine = reinterpret_cast<pcl::control_event_routine>(routinePtr);
                void* receiver = obj->property("hideReceiver").value<void*>();
                api_handle sender = obj->property("pclSender").value<api_handle>();
                if (sender) {
                    std::cout << "[PCL Bridge] Queueing HideEventRoutine for obj = " << obj << " sender = " << sender << std::endl;
                    QMetaObject::invokeMethod(this, [=]() {
                        routine(sender, receiver);
                    }, Qt::QueuedConnection);
                } else {
                    std::cout << "[PCL Bridge] PCLEventFilter Hide: Skipping event for " << obj << " because pclSender is null/unregistered" << std::endl;
                }
            }
        }
        return QObject::eventFilter(obj, event);
    }
};

// Global map to store pending show/hide routines set on hInterface before top-level QWidget is created
struct PendingInterfaceRoutines {
  pcl::control_event_routine showRoutine = nullptr;
  api_handle showReceiver = nullptr;
  pcl::control_event_routine hideRoutine = nullptr;
  api_handle hideReceiver = nullptr;
};
static std::unordered_map<control_handle, PendingInterfaceRoutines> g_pendingInterfaceRoutines;

static api_bool mock_SetShowEventRoutine(control_handle h, api_handle receiver,
                                     pcl::control_event_routine routine) {
  QWidget *widget = nullptr;
  api_handle clientPtr = nullptr;
  getWidgetAndClientForHandle(h, widget, clientPtr);

  std::cout << "[PCL Bridge] SetShowEventRoutine: h = " << h << " widget = " << widget << " receiver = " << receiver << " clientPtr = " << clientPtr << std::endl;
  if (!widget) {
    g_pendingInterfaceRoutines[h].showRoutine = routine;
    g_pendingInterfaceRoutines[h].showReceiver = receiver;
  } else {
    widget->setProperty("showRoutine", QVariant::fromValue(reinterpret_cast<void *>(routine)));
    widget->setProperty("showReceiver", QVariant::fromValue(reinterpret_cast<void *>(receiver)));
    widget->setProperty("pclSender", QVariant::fromValue(clientPtr));
    
    static PCLEventFilter filter;
    widget->installEventFilter(&filter);
  }
  return api_true;
}

static api_bool mock_SetHideEventRoutine(control_handle h, api_handle receiver,
                                     pcl::control_event_routine routine) {
  QWidget *widget = nullptr;
  api_handle clientPtr = nullptr;
  getWidgetAndClientForHandle(h, widget, clientPtr);

  std::cout << "[PCL Bridge] SetHideEventRoutine: h = " << h << " widget = " << widget << " receiver = " << receiver << " clientPtr = " << clientPtr << std::endl;
  if (!widget) {
    g_pendingInterfaceRoutines[h].hideRoutine = routine;
    g_pendingInterfaceRoutines[h].hideReceiver = receiver;
  } else {
    widget->setProperty("hideRoutine", QVariant::fromValue(reinterpret_cast<void *>(routine)));
    widget->setProperty("hideReceiver", QVariant::fromValue(reinterpret_cast<void *>(receiver)));
    widget->setProperty("pclSender", QVariant::fromValue(clientPtr));
    
    static PCLEventFilter filter;
    widget->installEventFilter(&filter);
  }
  return api_true;
}

static api_bool mock_SetEventRoutine(control_handle h, api_handle receiver,
                                     void *routine) {
  qDebug() << "[PCL Bridge] SetEventRoutine: control =" << h
           << "receiver =" << receiver << "routine =" << routine;
  return true;
}

static api_bool
mock_SetSliderValueUpdatedEventRoutine(control_handle h, api_handle receiver,
                                       pcl::value_event_routine routine) {
  QSlider *slider = reinterpret_cast<QSlider *>(h);
  qDebug() << "[PCL Bridge] SetSliderValueUpdatedEventRoutine: slider ="
           << slider << "receiver =" << receiver << "routine =" << routine;
  if (slider) {
    slider->setProperty("valueUpdatedRoutine",
                        QVariant::fromValue(reinterpret_cast<void *>(routine)));
    slider->setProperty(
        "valueUpdatedReceiver",
        QVariant::fromValue(reinterpret_cast<void *>(receiver)));
    // Store the PCL sender (client) so the dispatcher can cast it back to
    // Slider*
    auto clientIt = g_widgetToClient.find(h);
    slider->setProperty("pclSender",
                        QVariant::fromValue(clientIt != g_widgetToClient.end()
                                                ? clientIt->second
                                                : (api_handle)h));

    slider->disconnect(slider, &QSlider::valueChanged, nullptr, nullptr);

    QObject::connect(slider, &QSlider::valueChanged, [slider](int value) {
      void *r = slider->property("valueUpdatedRoutine").value<void *>();
      void *rec = slider->property("valueUpdatedReceiver").value<void *>();
      void *snd = slider->property("pclSender").value<void *>();
      if (r) {
        auto callback = reinterpret_cast<pcl::value_event_routine>(r);
        callback(reinterpret_cast<control_handle>(snd),
                 reinterpret_cast<control_handle>(rec), value);
      }
    });
    return true;
  }
  return false;
}

static api_bool mock_SetEditCompletedEventRoutine(control_handle h,
                                                  api_handle receiver,
                                                  pcl::event_routine routine) {
  QLineEdit *edit = reinterpret_cast<QLineEdit *>(h);
  qDebug() << "[PCL Bridge] SetEditCompletedEventRoutine: edit =" << edit
           << "receiver =" << receiver << "routine =" << routine;
  if (edit) {
    edit->setProperty("completedRoutine",
                      QVariant::fromValue(reinterpret_cast<void *>(routine)));
    edit->setProperty("completedReceiver",
                      QVariant::fromValue(reinterpret_cast<void *>(receiver)));
    auto clientIt = g_widgetToClient.find(h);
    edit->setProperty("pclSender",
                      QVariant::fromValue(clientIt != g_widgetToClient.end()
                                              ? clientIt->second
                                              : (api_handle)h));

    edit->disconnect(edit, &QLineEdit::editingFinished, nullptr, nullptr);

    QObject::connect(edit, &QLineEdit::editingFinished, [edit]() {
      void *r = edit->property("completedRoutine").value<void *>();
      void *rec = edit->property("completedReceiver").value<void *>();
      void *snd = edit->property("pclSender").value<void *>();
      if (r) {
        auto callback = reinterpret_cast<pcl::event_routine>(r);
        callback(reinterpret_cast<control_handle>(snd),
                 reinterpret_cast<control_handle>(rec));
      }
    });
    return true;
  }
  return false;
}

static api_bool
mock_SetTextUpdatedEventRoutine(control_handle h, api_handle receiver,
                                pcl::unicode_event_routine routine) {
  QLineEdit *edit = reinterpret_cast<QLineEdit *>(h);
  qDebug() << "[PCL Bridge] SetTextUpdatedEventRoutine: edit =" << edit
           << "receiver =" << receiver << "routine =" << routine;
  if (edit) {
    edit->setProperty("textUpdatedRoutine",
                      QVariant::fromValue(reinterpret_cast<void *>(routine)));
    edit->setProperty("textUpdatedReceiver",
                      QVariant::fromValue(reinterpret_cast<void *>(receiver)));
    auto clientIt = g_widgetToClient.find(h);
    edit->setProperty("pclSender",
                      QVariant::fromValue(clientIt != g_widgetToClient.end()
                                              ? clientIt->second
                                              : (api_handle)h));

    edit->disconnect(edit, &QLineEdit::textChanged, nullptr, nullptr);

    QObject::connect(
        edit, &QLineEdit::textChanged, [edit](const QString &text) {
          void *r = edit->property("textUpdatedRoutine").value<void *>();
          void *rec = edit->property("textUpdatedReceiver").value<void *>();
          void *snd = edit->property("pclSender").value<void *>();
          if (r) {
            auto callback = reinterpret_cast<pcl::unicode_event_routine>(r);
            callback(reinterpret_cast<control_handle>(snd),
                     reinterpret_cast<control_handle>(rec),
                     reinterpret_cast<const char16_type *>(text.utf16()));
          }
        });
    return true;
  }
  return false;
}

static api_bool
mock_SetComboBoxItemSelectedEventRoutine(control_handle h, api_handle receiver,
                                         pcl::value_event_routine routine) {
  QComboBox *combo = reinterpret_cast<QComboBox *>(h);
  qDebug() << "[PCL Bridge] SetComboBoxItemSelectedEventRoutine: combo ="
           << combo << "receiver =" << receiver << "routine =" << routine;
  if (combo) {
    combo->setProperty("itemSelectedRoutine",
                       QVariant::fromValue(reinterpret_cast<void *>(routine)));
    combo->setProperty("itemSelectedReceiver",
                       QVariant::fromValue(reinterpret_cast<void *>(receiver)));
    auto clientIt = g_widgetToClient.find(h);
    combo->setProperty("pclSender",
                       QVariant::fromValue(clientIt != g_widgetToClient.end()
                                               ? clientIt->second
                                               : (api_handle)h));

    combo->disconnect(combo, &QComboBox::currentIndexChanged, nullptr, nullptr);

    QObject::connect(
        combo, &QComboBox::currentIndexChanged, [combo](int index) {
          void *r = combo->property("itemSelectedRoutine").value<void *>();
          void *rec = combo->property("itemSelectedReceiver").value<void *>();
          void *snd = combo->property("pclSender").value<void *>();
          if (r) {
            auto callback = reinterpret_cast<pcl::value_event_routine>(r);
            callback(reinterpret_cast<control_handle>(snd),
                     reinterpret_cast<control_handle>(rec), index);
          }
        });
    return true;
  }
  return false;
}

static api_bool
mock_SetButtonCheckEventRoutine(control_handle h, api_handle receiver,
                                pcl::button_check_event_routine routine) {
  QCheckBox *check = reinterpret_cast<QCheckBox *>(h);
  qDebug() << "[PCL Bridge] SetButtonCheckEventRoutine: check =" << check
           << "receiver =" << receiver << "routine =" << routine;
  if (check) {
    check->setProperty("checkRoutine",
                       QVariant::fromValue(reinterpret_cast<void *>(routine)));
    check->setProperty("checkReceiver",
                       QVariant::fromValue(reinterpret_cast<void *>(receiver)));
    auto clientIt = g_widgetToClient.find(h);
    check->setProperty("pclSender",
                       QVariant::fromValue(clientIt != g_widgetToClient.end()
                                               ? clientIt->second
                                               : static_cast<api_handle>(nullptr)));

#if QT_VERSION >= QT_VERSION_CHECK(6, 7, 0)
    check->disconnect(check, &QCheckBox::checkStateChanged, nullptr, nullptr);

    QObject::connect(check, &QCheckBox::checkStateChanged,
                     [check](Qt::CheckState state) {
#else
    check->disconnect(check, &QCheckBox::stateChanged, nullptr, nullptr);

    QObject::connect(check, &QCheckBox::stateChanged, [check](int state) {
#endif
      void *r = check->property("checkRoutine").value<void *>();
      void *rec = check->property("checkReceiver").value<void *>();
      void *snd = check->property("pclSender").value<void *>();
      if (r && snd) {
        auto callback = reinterpret_cast<pcl::button_check_event_routine>(r);
        int32 pclState = 0;
        if (state == Qt::Checked)
          pclState = 1;
        else if (state == Qt::PartiallyChecked)
          pclState = 2;
        callback(reinterpret_cast<control_handle>(snd),
                 reinterpret_cast<control_handle>(rec), pclState);
      }
    });

    if (routine) {
      auto clientIt = g_widgetToClient.find(h);
      if (clientIt != g_widgetToClient.end() && clientIt->second) {
        int state = check->checkState();
        int32 pclState = (state == Qt::Checked) ? 1 : ((state == Qt::PartiallyChecked) ? 2 : 0);
        routine(reinterpret_cast<control_handle>(clientIt->second),
                reinterpret_cast<control_handle>(receiver), pclState);
      }
    }
    return true;
  }
  return false;
}

static api_bool mock_SetButtonClickEventRoutine(control_handle h, api_handle receiver,
                                pcl::button_click_event_routine routine) {
  QPushButton *btn = reinterpret_cast<QPushButton *>(h);
  qDebug() << "[PCL Bridge] SetButtonClickEventRoutine: btn =" << btn
           << "receiver =" << receiver << "routine =" << routine;
  if (btn) {
    btn->setProperty("clickRoutine",
                     QVariant::fromValue(reinterpret_cast<void *>(routine)));
    btn->setProperty("clickReceiver",
                     QVariant::fromValue(reinterpret_cast<void *>(receiver)));
    auto clientIt = g_widgetToClient.find(h);
    btn->setProperty("pclSender",
                     QVariant::fromValue(clientIt != g_widgetToClient.end()
                                             ? clientIt->second
                                             : (api_handle)h));

    btn->disconnect(btn, &QPushButton::clicked, nullptr, nullptr);

    QObject::connect(btn, &QPushButton::clicked, [btn](bool checked) {
      void *r = btn->property("clickRoutine").value<void *>();
      void *rec = btn->property("clickReceiver").value<void *>();
      void *snd = btn->property("pclSender").value<void *>();
      if (r) {
        auto callback = reinterpret_cast<pcl::button_click_event_routine>(r);
        callback(reinterpret_cast<control_handle>(snd),
                 reinterpret_cast<control_handle>(rec), checked);
      }
    });
    return true;
  }
  return false;
}

static void mock_GetClientRect(const_control_handle h, int32 *x1, int32 *y1,
                               int32 *x2, int32 *y2) {
  QWidget *targetWidget = nullptr;
  api_handle clientPtr = nullptr;
  getWidgetAndClientForHandle(const_cast<control_handle>(h), targetWidget, clientPtr);
  qDebug() << "[PCL Bridge] GetClientRect:" << targetWidget;
  if (targetWidget) {
    if (x1)
      *x1 = 0;
    if (y1)
      *y1 = 0;
    if (x2)
      *x2 = targetWidget->width();
    if (y2)
      *y2 = targetWidget->height();
  } else {
    if (x1) *x1 = 0;
    if (y1) *y1 = 0;
    if (x2) *x2 = 0;
    if (y2) *y2 = 0;
  }
}

static void mock_SetControlFixedSize(control_handle h, int32 w, int32 h_size) {
  QWidget *widget = reinterpret_cast<QWidget *>(h);
  qDebug() << "[PCL Bridge] SetControlFixedSize:" << widget << "width =" << w
           << "height =" << h_size;
  if (widget) {
    if (w == 0 && h_size == 0) {
      if (widget->layout()) {
        widget->layout()->setSizeConstraint(QLayout::SetFixedSize);
      } else {
        // Defer layout size constraint until layout is set
        widget->setProperty("pcl_wants_fixed_size", true);
        widget->setFixedSize(widget->sizeHint()); // Temporary lock
      }
      return;
    }
    
    if (w == 0) w = widget->sizeHint().width();
    if (h_size == 0) h_size = widget->sizeHint().height();
    
    if (w > 0 && h_size > 0) {
      widget->setFixedSize(w, h_size);
    } else if (w > 0) {
      widget->setFixedWidth(w);
    } else if (h_size > 0) {
      widget->setFixedHeight(h_size);
    }
  }
}

static void mock_SetControlBackgroundColor(control_handle h, uint32 color) {
  QWidget *widget = reinterpret_cast<QWidget *>(h);
  qDebug() << "[PCL Bridge] SetControlBackgroundColor:" << widget
           << "color =" << color;
  if (widget) {
    QPalette pal = widget->palette();
    // Pack color is typically ARGB or RGBA. Let's assume standard QColor
    // construction from packed QRgb
    pal.setColor(QPalette::Window, QColor::fromRgba(color));
    widget->setAutoFillBackground(true);
    widget->setPalette(pal);
  }
}

static void mock_SetControlVisible(control_handle h, api_bool visible) {
  QWidget *widget = reinterpret_cast<QWidget *>(h);
  qDebug() << "[PCL Bridge] SetControlVisible:" << widget
           << "visible =" << (bool)visible;
  if (widget) {
    widget->setVisible(visible);
  }
}

static void mock_SetControlEnabled(control_handle h, api_bool enabled) {
  QWidget *widget = reinterpret_cast<QWidget *>(h);
  qDebug() << "[PCL Bridge] SetControlEnabled:" << widget
           << "enabled =" << (bool)enabled;
  if (widget) {
    widget->setEnabled(enabled);
  }
}

static void mock_EnsureControlLayoutUpdated(control_handle h) {
  QWidget *widget = reinterpret_cast<QWidget *>(h);
  qDebug() << "[PCL Bridge] EnsureControlLayoutUpdated:" << widget;
  if (widget) {
    widget->adjustSize();
    qApp->processEvents();
  }
}

static void mock_SetChildControlToFocus(control_handle h,
                                        control_handle child) {
  QWidget *widget = reinterpret_cast<QWidget *>(h);
  QWidget *childWidget = reinterpret_cast<QWidget *>(child);
  qDebug() << "[PCL Bridge] SetChildControlToFocus: parent =" << widget
           << "child =" << childWidget;
  if (childWidget) {
    childWidget->setFocus();
  }
}

#include <QRegularExpression>
#include <QRegularExpressionValidator>

static api_bool mock_SetEditValidatingRegExp(control_handle h,
                                             const char16_type *pattern,
                                             api_bool caseSensitive) {
  QLineEdit *edit = reinterpret_cast<QLineEdit *>(h);
  QString regexStr =
      pattern ? QString::fromUtf16(reinterpret_cast<const char16_t *>(pattern))
              : QString();
  qDebug() << "[PCL Bridge] SetEditValidatingRegExp:" << edit
           << "pattern =" << regexStr
           << "caseSensitive =" << (bool)caseSensitive;
  if (edit && !regexStr.isEmpty()) {
    QRegularExpression regex(
        regexStr, caseSensitive ? QRegularExpression::NoPatternOption
                                : QRegularExpression::CaseInsensitiveOption);
    QRegularExpressionValidator *val =
        new QRegularExpressionValidator(regex, edit);
    edit->setValidator(val);
  }
  return true;
}

static void mock_SetSliderRange(control_handle h, int32 minVal, int32 maxVal) {
  QSlider *sl = reinterpret_cast<QSlider *>(h);
  qDebug() << "[PCL Bridge] SetSliderRange:" << sl << "range = [" << minVal
           << "," << maxVal << "]";
  if (sl) {
    sl->setRange(minVal, maxVal);
  }
}

static void mock_GetSliderRange(const_control_handle h, int32 *minVal,
                                int32 *maxVal) {
  const QSlider *sl = reinterpret_cast<const QSlider *>(h);
  if (sl) {
    if (minVal)
      *minVal = sl->minimum();
    if (maxVal)
      *maxVal = sl->maximum();
  }
  qDebug() << "[PCL Bridge] GetSliderRange:" << sl << "->"
           << (minVal ? *minVal : 0) << "," << (maxVal ? *maxVal : 0);
}

static void mock_SetSliderValue(control_handle h, int32 val) {
  QSlider *sl = reinterpret_cast<QSlider *>(h);
  qDebug() << "[PCL Bridge] SetSliderValue:" << sl << "value =" << val;
  if (sl) {
    sl->setValue(val);
  }
}

static int32 mock_GetSliderValue(const_control_handle h) {
  const QSlider *sl = reinterpret_cast<const QSlider *>(h);
  int32 val = sl ? sl->value() : 0;
  qDebug() << "[PCL Bridge] GetSliderValue:" << sl << "->" << val;
  return val;
}

static void mock_SetSliderStepSize(control_handle h, int32 step) {
  QSlider *sl = reinterpret_cast<QSlider *>(h);
  if (sl) {
    sl->setSingleStep(step);
  }
}

static int32 mock_GetSliderStepSize(const_control_handle h) {
  const QSlider *sl = reinterpret_cast<const QSlider *>(h);
  return sl ? sl->singleStep() : 1;
}

static void mock_SetSliderPageSize(control_handle h, int32 page) {
  QSlider *sl = reinterpret_cast<QSlider *>(h);
  if (sl) {
    sl->setPageStep(page);
  }
}

static int32 mock_GetSliderPageSize(const_control_handle h) {
  const QSlider *sl = reinterpret_cast<const QSlider *>(h);
  return sl ? sl->pageStep() : 10;
}

static void mock_SetSliderTickInterval(control_handle h, int32 interval) {
  QSlider *sl = reinterpret_cast<QSlider *>(h);
  if (sl) {
    sl->setTickInterval(interval);
  }
}

static int32 mock_GetSliderTickInterval(const_control_handle h) {
  const QSlider *sl = reinterpret_cast<const QSlider *>(h);
  return sl ? sl->tickInterval() : 0;
}

static void mock_SetSliderTickStyle(control_handle h, int32 style) {
  QSlider *sl = reinterpret_cast<QSlider *>(h);
  if (sl) {
    sl->setTickPosition(style ? QSlider::TicksBelow : QSlider::NoTicks);
  }
}

static int32 mock_GetSliderTickStyle(const_control_handle h) {
  const QSlider *sl = reinterpret_cast<const QSlider *>(h);
  return sl ? (sl->tickPosition() == QSlider::NoTicks ? 0 : 1) : 0;
}

static void mock_SetSliderTrackingEnabled(control_handle h, api_bool enable) {
  QSlider *sl = reinterpret_cast<QSlider *>(h);
  if (sl) {
    sl->setTracking(enable);
  }
}

// Control/ Extended Functionality
static void mock_GetFrameRect(const_control_handle h, int32 *x0, int32 *y0, int32 *x1, int32 *y1) {
  const QWidget *w = reinterpret_cast<const QWidget *>(h);
  if (w) {
    QRect r = w->frameGeometry();
    if (x0) *x0 = r.left();
    if (y0) *y0 = r.top();
    if (x1) *x1 = r.right();
    if (y1) *y1 = r.bottom();
  }
}

static void mock_SetClientRect(control_handle h, int32 x0, int32 y0, int32 x1, int32 y1) {
  QWidget *w = reinterpret_cast<QWidget *>(h);
  if (w) w->setGeometry(x0, y0, std::max(0, x1 - x0 + 1), std::max(0, y1 - y0 + 1));
}

static void mock_GetControlExpansionEnabled(const_control_handle h, api_bool *horz, api_bool *vert) {
  const QWidget *w = reinterpret_cast<const QWidget *>(h);
  if (w) {
    QSizePolicy sp = w->sizePolicy();
    if (horz) *horz = (sp.horizontalPolicy() & QSizePolicy::ExpandFlag) != 0;
    if (vert) *vert = (sp.verticalPolicy() & QSizePolicy::ExpandFlag) != 0;
  }
}

static void mock_SetControlExpansionEnabled(control_handle h, api_bool horz, api_bool vert) {
  QWidget *w = reinterpret_cast<QWidget *>(h);
  if (w) {
    QSizePolicy sp = w->sizePolicy();
    sp.setHorizontalPolicy(horz ? QSizePolicy::Expanding : QSizePolicy::Preferred);
    sp.setVerticalPolicy(vert ? QSizePolicy::Expanding : QSizePolicy::Preferred);
    w->setSizePolicy(sp);
  }
}

static api_bool mock_GetControlUnderMouseStatus(const_control_handle h) {
  const QWidget *w = reinterpret_cast<const QWidget *>(h);
  return w ? w->underMouse() : false;
}

static void mock_BringControlToFront(control_handle h) {
  QWidget *w = reinterpret_cast<QWidget *>(h);
  if (w) w->raise();
}

static void mock_SendControlToBack(control_handle h) {
  QWidget *w = reinterpret_cast<QWidget *>(h);
  if (w) w->lower();
}

static void mock_StackControls(control_handle stackThis, control_handle underThis) {
  QWidget *wStack = reinterpret_cast<QWidget *>(stackThis);
  QWidget *wUnder = reinterpret_cast<QWidget *>(underThis);
  if (wStack && wUnder) wStack->stackUnder(wUnder);
}

static sizer_handle mock_GetControlSizer(const_control_handle h) {
  const QWidget *w = reinterpret_cast<const QWidget *>(h);
  return w ? reinterpret_cast<sizer_handle>(w->layout()) : nullptr;
}

static void mock_GlobalToLocal(const_control_handle h, int32 *x, int32 *y) {
  const QWidget *w = reinterpret_cast<const QWidget *>(h);
  if (w && x && y) {
    QPoint p = w->mapFromGlobal(QPoint(*x, *y));
    *x = p.x(); *y = p.y();
  }
}

static void mock_LocalToGlobal(const_control_handle h, int32 *x, int32 *y) {
  const QWidget *w = reinterpret_cast<const QWidget *>(h);
  if (w && x && y) {
    QPoint p = w->mapToGlobal(QPoint(*x, *y));
    *x = p.x(); *y = p.y();
  }
}

static void mock_ParentToLocal(const_control_handle h, int32 *x, int32 *y) {
  const QWidget *w = reinterpret_cast<const QWidget *>(h);
  if (w && x && y) {
    QPoint p = w->mapFromParent(QPoint(*x, *y));
    *x = p.x(); *y = p.y();
  }
}

static void mock_LocalToParent(const_control_handle h, int32 *x, int32 *y) {
  const QWidget *w = reinterpret_cast<const QWidget *>(h);
  if (w && x && y) {
    QPoint p = w->mapToParent(QPoint(*x, *y));
    *x = p.x(); *y = p.y();
  }
}

static void mock_ControlToLocal(const_control_handle hSrc, const_control_handle hDst, int32 *x, int32 *y) {
  const QWidget *wSrc = reinterpret_cast<const QWidget *>(hSrc);
  const QWidget *wDst = reinterpret_cast<const QWidget *>(hDst);
  if (wSrc && wDst && x && y) {
    QPoint globalPos = wSrc->mapToGlobal(QPoint(*x, *y));
    QPoint p = wDst->mapFromGlobal(globalPos);
    *x = p.x(); *y = p.y();
  }
}

static void mock_LocalToControl(const_control_handle hSrc, const_control_handle hDst, int32 *x, int32 *y) {
  mock_ControlToLocal(hSrc, hDst, x, y);
}

static control_handle mock_GetChildByPos(const_control_handle h, int32 x, int32 y) {
  const QWidget *w = reinterpret_cast<const QWidget *>(h);
  return w ? reinterpret_cast<control_handle>(w->childAt(x, y)) : nullptr;
}

static void mock_GetChildrenRect(const_control_handle h, int32 *x0, int32 *y0, int32 *x1, int32 *y1) {
  const QWidget *w = reinterpret_cast<const QWidget *>(h);
  if (w) {
    QRect r = w->childrenRect();
    if (x0) *x0 = r.left();
    if (y0) *y0 = r.top();
    if (x1) *x1 = r.right();
    if (y1) *y1 = r.bottom();
  }
}

static api_bool mock_GetControlAncestry(const_control_handle hChild, const_control_handle hAncestor) {
  const QWidget *c = reinterpret_cast<const QWidget *>(hChild);
  const QWidget *a = reinterpret_cast<const QWidget *>(hAncestor);
  return (c && a) ? c->isAncestorOf(a) : false;
}

static control_handle mock_GetControlParent(const_control_handle h) {
  const QWidget *w = reinterpret_cast<const QWidget *>(h);
  return w ? reinterpret_cast<control_handle>(w->parentWidget()) : nullptr;
}

static control_handle mock_GetControlWindow(const_control_handle h) {
  const QWidget *w = reinterpret_cast<const QWidget *>(h);
  return w ? reinterpret_cast<control_handle>(w->window()) : nullptr;
}

static api_bool mock_GetControlEnabled(const_control_handle h) {
  const QWidget *w = reinterpret_cast<const QWidget *>(h);
  return w ? w->isEnabled() : false;
}

static api_bool mock_GetControlMouseTrackingEnabled(const_control_handle h) {
  const QWidget *w = reinterpret_cast<const QWidget *>(h);
  return w ? w->hasMouseTracking() : false;
}

static void mock_SetControlMouseTrackingEnabled(control_handle h, api_bool enable) {
  QWidget *w = reinterpret_cast<QWidget *>(h);
  if (w) w->setMouseTracking(enable != 0);
}

static void mock_GetControlVisibleRect(const_control_handle h, int32 *x0, int32 *y0, int32 *x1, int32 *y1) {
  const QWidget *w = reinterpret_cast<const QWidget *>(h);
  if (w) {
    QRect r = w->visibleRegion().boundingRect();
    if (x0) *x0 = r.left();
    if (y0) *y0 = r.top();
    if (x1) *x1 = r.right();
    if (y1) *y1 = r.bottom();
  }
}

static api_bool mock_GetWindowState(const_control_handle h, api_bool *active, api_bool *modal, api_bool *maximized, api_bool *minimized) {
  const QWidget *w = reinterpret_cast<const QWidget *>(h);
  if (!w || !w->isWindow()) return false;
  if (active) *active = w->isActiveWindow();
  if (modal) *modal = w->isModal();
  if (maximized) *maximized = w->isMaximized();
  if (minimized) *minimized = w->isMinimized();
  return true;
}

static void mock_ActivateWindow(control_handle h) {
  QWidget *w = reinterpret_cast<QWidget *>(h);
  if (w) { w->activateWindow(); w->raise(); }
}

static api_bool mock_GetControlFocus(const_control_handle h) {
  const QWidget *w = reinterpret_cast<const QWidget *>(h);
  return (w && g_widgetToClient.count(const_cast<control_handle>(h)) > 0) ? w->hasFocus() : false;
}

static void mock_SetControlFocus(control_handle h, api_bool focus) {
  QWidget *w = reinterpret_cast<QWidget *>(h);
  if (w && g_widgetToClient.count(h) > 0) { if (focus) w->setFocus(); else w->clearFocus(); }
}

static control_handle mock_GetFocusChildControl(const_control_handle h) {
  const QWidget *w = reinterpret_cast<const QWidget *>(h);
  return (w && g_widgetToClient.count(const_cast<control_handle>(h)) > 0) ? reinterpret_cast<control_handle>(w->focusWidget()) : nullptr;
}

static control_handle mock_GetChildControlToFocus(const_control_handle h) {
  const QWidget *w = reinterpret_cast<const QWidget *>(h);
  return (w && g_widgetToClient.count(const_cast<control_handle>(h)) > 0) ? reinterpret_cast<control_handle>(w->focusWidget()) : nullptr;
}

static control_handle mock_GetNextSiblingControlToFocus(const_control_handle h) {
  const QWidget *w = reinterpret_cast<const QWidget *>(h);
  return (w && g_widgetToClient.count(const_cast<control_handle>(h)) > 0) ? reinterpret_cast<control_handle>(w->nextInFocusChain()) : nullptr;
}

static void mock_SetNextSiblingControlToFocus(control_handle h, control_handle hNext) {
  QWidget *w = reinterpret_cast<QWidget *>(h);
  QWidget *wNext = reinterpret_cast<QWidget *>(hNext);
  if (w && wNext && g_widgetToClient.count(h) > 0 && g_widgetToClient.count(hNext) > 0) QWidget::setTabOrder(w, wNext);
}

static api_bool mock_GetControlUpdatesEnabled(const_control_handle h) {
  const QWidget *w = reinterpret_cast<const QWidget *>(h);
  return w ? w->updatesEnabled() : true;
}

static void mock_SetControlUpdatesEnabled(control_handle h, api_bool enable) {
  QWidget *w = reinterpret_cast<QWidget *>(h);
  if (w) w->setUpdatesEnabled(enable != 0);
}

static void mock_UpdateControl(control_handle h) {
  QWidget *w = reinterpret_cast<QWidget *>(h);
  if (w) w->update();
}

static void mock_UpdateControlRect(control_handle h, int32 x, int32 y, int32 w_sz, int32 h_sz) {
  QWidget *w = reinterpret_cast<QWidget *>(h);
  if (w) w->update(x, y, w_sz, h_sz);
}

static void mock_RepaintControl(control_handle h) {
  QWidget *w = reinterpret_cast<QWidget *>(h);
  if (w) w->repaint();
}

static void mock_RepaintControlRect(control_handle h, int32 x, int32 y, int32 w_sz, int32 h_sz) {
  QWidget *w = reinterpret_cast<QWidget *>(h);
  if (w) w->repaint(x, y, w_sz, h_sz);
}

static void mock_RestyleControl(control_handle h) {
  QWidget *w = reinterpret_cast<QWidget *>(h);
  if (w) {
    w->style()->unpolish(w);
    w->style()->polish(w);
    w->update();
  }
}

static void mock_ScrollControl(control_handle h, int32 dx, int32 dy) {
  QWidget *w = reinterpret_cast<QWidget *>(h);
  if (w) w->scroll(dx, dy);
}

static void mock_ScrollControlRect(control_handle h, int32 dx, int32 dy, int32 x, int32 y, int32 w_sz, int32 h_sz) {
  QWidget *w = reinterpret_cast<QWidget *>(h);
  if (w) w->scroll(dx, dy, QRect(x, y, w_sz, h_sz));
}

static cursor_handle mock_GetControlCursor(const_control_handle h) {
  const QWidget *w = reinterpret_cast<const QWidget *>(h);
  return w ? reinterpret_cast<cursor_handle>(new QCursor(w->cursor())) : nullptr;
}

static void mock_SetControlCursor(control_handle h, const_cursor_handle c) {
  QWidget *w = reinterpret_cast<QWidget *>(h);
  const QCursor *cursor = reinterpret_cast<const QCursor *>(c);
  if (w && cursor) w->setCursor(*cursor);
}

static void mock_SetControlCursorToParent(control_handle h) {
  QWidget *w = reinterpret_cast<QWidget *>(h);
  if (w) w->unsetCursor();
}

static api_bool mock_GetControlStyleSheet(const_control_handle h, char16_type *sheet, size_type *len) {
  const QWidget *w = reinterpret_cast<const QWidget *>(h);
  return copyStringToChar16(w ? w->styleSheet() : QString(), sheet, len);
}

static void mock_SetControlStyleSheet(control_handle h, const char16_type *sheet) {
  QWidget *w = reinterpret_cast<QWidget *>(h);
  if (w) w->setStyleSheet(sheet ? QString::fromUtf16(reinterpret_cast<const char16_t *>(sheet)) : QString());
}

static uint32 mock_GetControlBackgroundColor(const_control_handle h) {
  const QWidget *w = reinterpret_cast<const QWidget *>(h);
  return w ? w->palette().color(QPalette::Window).rgba() : 0xff000000;
}

static uint32 mock_GetControlForegroundColor(const_control_handle h) {
  const QWidget *w = reinterpret_cast<const QWidget *>(h);
  return w ? w->palette().color(QPalette::WindowText).rgba() : 0xff000000;
}

static void mock_SetControlForegroundColor(control_handle h, uint32 color) {
  QWidget *w = reinterpret_cast<QWidget *>(h);
  if (w) {
    QPalette pal = w->palette();
    pal.setColor(QPalette::WindowText, QColor::fromRgba(color));
    w->setPalette(pal);
  }
}

static uint32 mock_GetControlCanvasColor(const_control_handle h) {
  const QWidget *w = reinterpret_cast<const QWidget *>(h);
  return w ? w->palette().color(QPalette::Base).rgba() : 0xffffffff;
}

static void mock_SetControlCanvasColor(control_handle h, uint32 color) {
  QWidget *w = reinterpret_cast<QWidget *>(h);
  if (w) {
    QPalette pal = w->palette();
    pal.setColor(QPalette::Base, QColor::fromRgba(color));
    w->setPalette(pal);
  }
}

static uint32 mock_GetControlAlternateCanvasColor(const_control_handle h) {
  const QWidget *w = reinterpret_cast<const QWidget *>(h);
  return w ? w->palette().color(QPalette::AlternateBase).rgba() : 0xfff0f0f0;
}

static void mock_SetControlAlternateCanvasColor(control_handle h, uint32 color) {
  QWidget *w = reinterpret_cast<QWidget *>(h);
  if (w) {
    QPalette pal = w->palette();
    pal.setColor(QPalette::AlternateBase, QColor::fromRgba(color));
    w->setPalette(pal);
  }
}

static uint32 mock_GetControlButtonColor(const_control_handle h) {
  const QWidget *w = reinterpret_cast<const QWidget *>(h);
  return w ? w->palette().color(QPalette::Button).rgba() : 0xffe0e0e0;
}

static void mock_SetControlButtonColor(control_handle h, uint32 color) {
  QWidget *w = reinterpret_cast<QWidget *>(h);
  if (w) {
    QPalette pal = w->palette();
    pal.setColor(QPalette::Button, QColor::fromRgba(color));
    w->setPalette(pal);
  }
}

static uint32 mock_GetControlButtonTextColor(const_control_handle h) {
  const QWidget *w = reinterpret_cast<const QWidget *>(h);
  return w ? w->palette().color(QPalette::ButtonText).rgba() : 0xff000000;
}

static void mock_SetControlButtonTextColor(control_handle h, uint32 color) {
  QWidget *w = reinterpret_cast<QWidget *>(h);
  if (w) {
    QPalette pal = w->palette();
    pal.setColor(QPalette::ButtonText, QColor::fromRgba(color));
    w->setPalette(pal);
  }
}

static uint32 mock_GetControlHighlightColor(const_control_handle h) {
  const QWidget *w = reinterpret_cast<const QWidget *>(h);
  return w ? w->palette().color(QPalette::Highlight).rgba() : 0xff0000ff;
}

static void mock_SetControlHighlightColor(control_handle h, uint32 color) {
  QWidget *w = reinterpret_cast<QWidget *>(h);
  if (w) {
    QPalette pal = w->palette();
    pal.setColor(QPalette::Highlight, QColor::fromRgba(color));
    w->setPalette(pal);
  }
}

static uint32 mock_GetControlHighlightedTextColor(const_control_handle h) {
  const QWidget *w = reinterpret_cast<const QWidget *>(h);
  return w ? w->palette().color(QPalette::HighlightedText).rgba() : 0xffffffff;
}

static void mock_SetControlHighlightedTextColor(control_handle h, uint32 color) {
  QWidget *w = reinterpret_cast<QWidget *>(h);
  if (w) {
    QPalette pal = w->palette();
    pal.setColor(QPalette::HighlightedText, QColor::fromRgba(color));
    w->setPalette(pal);
  }
}

static void mock_GetWindowOpacity(const_control_handle h, double *op) {
  const QWidget *w = reinterpret_cast<const QWidget *>(h);
  if (op) *op = w ? w->windowOpacity() : 1.0;
}

static void mock_SetWindowOpacity(control_handle h, double op) {
  QWidget *w = reinterpret_cast<QWidget *>(h);
  if (w) w->setWindowOpacity(op);
}

static api_bool mock_GetInfoText(const_control_handle h, char16_type *text, size_type *len) {
  const QWidget *w = reinterpret_cast<const QWidget *>(h);
  return copyStringToChar16(w ? w->statusTip() : QString(), text, len);
}

static void mock_SetInfoText(control_handle h, const char16_type *text) {
  QWidget *w = reinterpret_cast<QWidget *>(h);
  if (w) w->setStatusTip(text ? QString::fromUtf16(reinterpret_cast<const char16_t *>(text)) : QString());
}

static api_bool mock_GetRealTimePreviewActive(const_control_handle /*h*/) {
  return false;
}

static void mock_SetRealTimePreviewActive(control_handle /*h*/, api_bool /*active*/) {}

static api_bool mock_GetTrackViewActive(const_control_handle /*h*/) {
  return false;
}

static void mock_SetTrackViewActive(control_handle /*h*/, api_bool /*active*/) {}

static api_bool mock_GetWindowToolTip(const_control_handle h, char16_type *text, size_type *len) {
  const QWidget *w = reinterpret_cast<const QWidget *>(h);
  return copyStringToChar16(w ? w->toolTip() : QString(), text, len);
}

static api_bool mock_GetControlDevicePixelRatio(const_control_handle h, double *ratio) {
  const QWidget *w = reinterpret_cast<const QWidget *>(h);
  if (ratio) *ratio = w ? w->devicePixelRatio() : 1.0;
  return true;
}

// Class A Containers (Sizer, Dialog, Frame, GroupBox, TabBox)
static control_handle mock_GetSizerParentControl(const_sizer_handle h) {
  const QLayout *lay = reinterpret_cast<const QLayout *>(h);
  return lay ? reinterpret_cast<control_handle>(lay->parentWidget()) : nullptr;
}

static api_bool mock_GetSizerOrientation(const_sizer_handle h) {
  const QBoxLayout *lay = reinterpret_cast<const QBoxLayout *>(h);
  return lay ? (lay->direction() == QBoxLayout::TopToBottom || lay->direction() == QBoxLayout::BottomToTop) : true;
}

static int32 mock_GetSizerCount(const_sizer_handle h) {
  const QLayout *lay = reinterpret_cast<const QLayout *>(h);
  return lay ? lay->count() : 0;
}

static int32 mock_GetSizerIndex(const_sizer_handle h, const_sizer_handle hChild) {
  const QLayout *lay = reinterpret_cast<const QLayout *>(h);
  const QLayout *child = reinterpret_cast<const QLayout *>(hChild);
  if (!lay || !child) return -1;
  for (int i = 0; i < lay->count(); ++i) {
    if (lay->itemAt(i)->layout() == child) return i;
  }
  return -1;
}

static int32 mock_GetSizerControlIndex(const_sizer_handle h, const_control_handle hCtrl) {
  const QLayout *lay = reinterpret_cast<const QLayout *>(h);
  const QWidget *w = reinterpret_cast<const QWidget *>(hCtrl);
  if (!lay || !w) return -1;
  for (int i = 0; i < lay->count(); ++i) {
    if (lay->itemAt(i)->widget() == w) return i;
  }
  return -1;
}

static void mock_RemoveSizer(sizer_handle h, sizer_handle childSizer) {
  QLayout *lay = reinterpret_cast<QLayout *>(h);
  QLayout *child = reinterpret_cast<QLayout *>(childSizer);
  if (lay && child) lay->removeItem(child);
}

static void mock_RemoveSizerControl(sizer_handle h, control_handle c) {
  QLayout *lay = reinterpret_cast<QLayout *>(h);
  QWidget *w = reinterpret_cast<QWidget *>(c);
  if (lay && w) lay->removeWidget(w);
}

static int32 mock_GetSizerMargin(const_sizer_handle h) {
  const QLayout *lay = reinterpret_cast<const QLayout *>(h);
  return lay ? lay->contentsMargins().left() : 0;
}

static int32 mock_GetSizerSpacing(const_sizer_handle h) {
  const QLayout *lay = reinterpret_cast<const QLayout *>(h);
  return lay ? lay->spacing() : 0;
}

static api_bool mock_GetSizerResourcePixelRatio(const_sizer_handle /*h*/, double *ratio) {
  if (ratio) *ratio = 1.0;
  return true;
}

static api_bool mock_GetSizerDevicePixelRatio(const_sizer_handle /*h*/, double *ratio) {
  if (ratio) *ratio = 1.0;
  return true;
}

static void mock_OpenDialog(control_handle h) {
  QDialog *dlg = reinterpret_cast<QDialog *>(h);
  if (dlg) dlg->show();
}

static api_bool mock_GetDialogResizable(const_control_handle h) {
  const QWidget *w = reinterpret_cast<const QWidget *>(h);
  return w ? (w->maximumSize() != w->minimumSize()) : true;
}

static void mock_SetDialogResizable(control_handle h, api_bool resizable) {
  QWidget *w = reinterpret_cast<QWidget *>(h);
  if (w && !resizable) {
    w->setFixedSize(w->size());
  }
}

static control_handle mock_CreateFrame(api_handle /*hModule*/, api_handle client, control_handle parent, uint32 /*flags*/) {
  QWidget *parentW = reinterpret_cast<QWidget *>(parent);
  QFrame *frame = new QFrame(parentW);
  control_handle ch = reinterpret_cast<control_handle>(frame);
  if (client) g_widgetToClient[ch] = client;
  return ch;
}

static int32 mock_GetFrameStyle(const_control_handle h) {
  const QFrame *f = reinterpret_cast<const QFrame *>(h);
  return f ? f->frameStyle() : 0;
}

static void mock_SetFrameStyle(control_handle h, int32 style) {
  QFrame *f = reinterpret_cast<QFrame *>(h);
  if (f) f->setFrameStyle(style);
}

static int32 mock_GetFrameLineWidth(const_control_handle h) {
  const QFrame *f = reinterpret_cast<const QFrame *>(h);
  return f ? f->lineWidth() : 1;
}

static void mock_SetFrameLineWidth(control_handle h, int32 w) {
  QFrame *f = reinterpret_cast<QFrame *>(h);
  if (f) f->setLineWidth(w);
}

static int32 mock_GetFrameBorderWidth(const_control_handle h) {
  const QFrame *f = reinterpret_cast<const QFrame *>(h);
  return f ? f->frameWidth() : 1;
}

static api_bool mock_GetGroupBoxTitle(const_control_handle h, char16_type *title, size_type *len) {
  const QGroupBox *gb = reinterpret_cast<const QGroupBox *>(h);
  return copyStringToChar16(gb ? gb->title() : QString(), title, len);
}

static void mock_SetGroupBoxTitle(control_handle h, const char16_type *title) {
  QGroupBox *gb = reinterpret_cast<QGroupBox *>(h);
  if (gb) gb->setTitle(title ? QString::fromUtf16(reinterpret_cast<const char16_t *>(title)) : QString());
}

static api_bool mock_GetGroupBoxCheckable(const_control_handle h) {
  const QGroupBox *gb = reinterpret_cast<const QGroupBox *>(h);
  return gb ? gb->isCheckable() : false;
}

static void mock_SetGroupBoxCheckable(control_handle h, api_bool checkable) {
  QGroupBox *gb = reinterpret_cast<QGroupBox *>(h);
  if (gb) gb->setCheckable(checkable != 0);
}

static api_bool mock_GetGroupBoxChecked(const_control_handle h) {
  const QGroupBox *gb = reinterpret_cast<const QGroupBox *>(h);
  return gb ? gb->isChecked() : false;
}

static void mock_SetGroupBoxChecked(control_handle h, api_bool checked) {
  QGroupBox *gb = reinterpret_cast<QGroupBox *>(h);
  if (gb) gb->setChecked(checked != 0);
}

static control_handle mock_CreateTabBox(api_handle /*hModule*/, api_handle client, control_handle parent, uint32 /*flags*/) {
  QWidget *p = reinterpret_cast<QWidget *>(parent);
  QTabWidget *tabs = new QTabWidget(p);
  control_handle ch = reinterpret_cast<control_handle>(tabs);
  if (client) g_widgetToClient[ch] = client;
  return ch;
}

static int32 mock_GetTabBoxLength(const_control_handle h) {
  const QTabWidget *tabs = reinterpret_cast<const QTabWidget *>(h);
  return tabs ? tabs->count() : 0;
}

static int32 mock_GetTabBoxCurrentPageIndex(const_control_handle h) {
  const QTabWidget *tabs = reinterpret_cast<const QTabWidget *>(h);
  return tabs ? tabs->currentIndex() : 0;
}

static void mock_SetTabBoxCurrentPageIndex(control_handle h, int32 idx) {
  QTabWidget *tabs = reinterpret_cast<QTabWidget *>(h);
  if (tabs) tabs->setCurrentIndex(idx);
}

static control_handle mock_GetTabBoxPageByIndex(const_control_handle h, int32 idx) {
  const QTabWidget *tabs = reinterpret_cast<const QTabWidget *>(h);
  return tabs ? reinterpret_cast<control_handle>(tabs->widget(idx)) : nullptr;
}

static void mock_InsertTabBoxPage(control_handle h, int32 idx, control_handle pageCtrl, const char16_type *label, const_bitmap_handle /*icon*/) {
  QTabWidget *tabs = reinterpret_cast<QTabWidget *>(h);
  QWidget *w = reinterpret_cast<QWidget *>(pageCtrl);
  QString str = label ? QString::fromUtf16(reinterpret_cast<const char16_t *>(label)) : QString();
  if (tabs && w) {
    if (idx < 0) tabs->addTab(w, str);
    else tabs->insertTab(idx, w, str);
  }
}

static void mock_RemoveTabBoxPage(control_handle h, int32 idx) {
  QTabWidget *tabs = reinterpret_cast<QTabWidget *>(h);
  if (tabs) tabs->removeTab(idx);
}

static int32 mock_GetTabBoxPosition(const_control_handle h) {
  const QTabWidget *tabs = reinterpret_cast<const QTabWidget *>(h);
  return (tabs && tabs->tabPosition() == QTabWidget::South) ? 1 : 0;
}

static void mock_SetTabBoxPosition(control_handle h, int32 pos) {
  QTabWidget *tabs = reinterpret_cast<QTabWidget *>(h);
  if (tabs) tabs->setTabPosition(pos == 1 ? QTabWidget::South : QTabWidget::North);
}

static api_bool mock_GetTabBoxPageEnabled(const_control_handle h, int32 idx) {
  const QTabWidget *tabs = reinterpret_cast<const QTabWidget *>(h);
  return tabs ? tabs->isTabEnabled(idx) : false;
}

static void mock_SetTabBoxPageEnabled(control_handle h, int32 idx, api_bool enable) {
  QTabWidget *tabs = reinterpret_cast<QTabWidget *>(h);
  if (tabs) tabs->setTabEnabled(idx, enable != 0);
}

static api_bool mock_GetTabBoxPageLabel(const_control_handle h, int32 idx, char16_type *label, size_type *len) {
  const QTabWidget *tabs = reinterpret_cast<const QTabWidget *>(h);
  return copyStringToChar16(tabs ? tabs->tabText(idx) : QString(), label, len);
}

static void mock_SetTabBoxPageLabel(control_handle h, int32 idx, const char16_type *label) {
  QTabWidget *tabs = reinterpret_cast<QTabWidget *>(h);
  if (tabs) tabs->setTabText(idx, label ? QString::fromUtf16(reinterpret_cast<const char16_t *>(label)) : QString());
}

// Class B Interactive Widgets
static control_handle mock_CreateRadioButton(api_handle /*hModule*/, api_handle client, const char16_type *text, control_handle parent, uint32 /*flags*/) {
  QWidget *p = reinterpret_cast<QWidget *>(parent);
  QString str = text ? QString::fromUtf16(reinterpret_cast<const char16_t *>(text)) : QString();
  QRadioButton *rb = new QRadioButton(str, p);
  control_handle ch = reinterpret_cast<control_handle>(rb);
  if (client) g_widgetToClient[ch] = client;
  return ch;
}

static api_bool mock_GetButtonText(const_control_handle h, char16_type *text, size_type *len) {
  const QAbstractButton *btn = reinterpret_cast<const QAbstractButton *>(h);
  return copyStringToChar16(btn ? btn->text() : QString(), text, len);
}

static api_bool mock_GetButtonPushed(const_control_handle h) {
  const QAbstractButton *btn = reinterpret_cast<const QAbstractButton *>(h);
  return btn ? btn->isDown() : false;
}

static void mock_SetButtonPushed(control_handle h, api_bool pushed) {
  QAbstractButton *btn = reinterpret_cast<QAbstractButton *>(h);
  if (btn) btn->setDown(pushed != 0);
}

static api_bool mock_GetButtonDefaultEnabled(const_control_handle h) {
  const QPushButton *btn = reinterpret_cast<const QPushButton *>(h);
  return btn ? btn->isDefault() : false;
}

static control_handle mock_CreateTextBox(api_handle /*hModule*/, api_handle client, const char16_type *text, control_handle parent, uint32 /*flags*/) {
  QWidget *p = reinterpret_cast<QWidget *>(parent);
  QString str = text ? QString::fromUtf16(reinterpret_cast<const char16_t *>(text)) : QString();
  QTextEdit *tb = new QTextEdit(str, p);
  control_handle ch = reinterpret_cast<control_handle>(tb);
  if (client) g_widgetToClient[ch] = client;
  return ch;
}

static api_bool mock_GetTextBoxText(const_control_handle h, char16_type *text, size_type *len) {
  const QTextEdit *tb = reinterpret_cast<const QTextEdit *>(h);
  return copyStringToChar16(tb ? tb->toPlainText() : QString(), text, len);
}

static void mock_SetTextBoxText(control_handle h, const char16_type *text) {
  QTextEdit *tb = reinterpret_cast<QTextEdit *>(h);
  if (tb) tb->setPlainText(text ? QString::fromUtf16(reinterpret_cast<const char16_t *>(text)) : QString());
}

static void mock_RemoveComboBoxItem(control_handle h, int32 idx) {
  QComboBox *cb = reinterpret_cast<QComboBox *>(h);
  if (cb) cb->removeItem(idx);
}

static control_handle mock_CreateBitmapBox(api_handle /*hModule*/, api_handle client, const_bitmap_handle /*bitmap*/, control_handle parent, uint32 /*flags*/) {
  QWidget *p = reinterpret_cast<QWidget *>(parent);
  QLabel *lbl = new QLabel(p);
  control_handle ch = reinterpret_cast<control_handle>(lbl);
  if (client) g_widgetToClient[ch] = client;
  return ch;
}

static control_handle mock_CreateTreeBox(api_handle /*hModule*/, api_handle client, control_handle parent, uint32 /*flags*/) {
  QWidget *p = reinterpret_cast<QWidget *>(parent);
  QTreeWidget *tree = new QTreeWidget(p);
  control_handle ch = reinterpret_cast<control_handle>(tree);
  if (client) g_widgetToClient[ch] = client;
  return ch;
}

static int32 mock_GetTreeBoxChildCount(const_control_handle h) {
  const QTreeWidget *tree = reinterpret_cast<const QTreeWidget *>(h);
  return tree ? tree->topLevelItemCount() : 0;
}

static void mock_ClearTreeBox(control_handle h) {
  QTreeWidget *tree = reinterpret_cast<QTreeWidget *>(h);
  if (tree) tree->clear();
}

static control_handle mock_CreateScrollBox(api_handle /*hModule*/, api_handle client, control_handle parent, uint32 /*flags*/) {
  QWidget *p = reinterpret_cast<QWidget *>(parent);
  QScrollArea *sa = new QScrollArea(p);
  control_handle ch = reinterpret_cast<control_handle>(sa);
  if (client) g_widgetToClient[ch] = client;
  return ch;
}

static api_bool mock_GetSliderTrackingEnabled(const_control_handle h) {
  const QSlider *sl = reinterpret_cast<const QSlider *>(h);
  return sl ? sl->hasTracking() : true;
}

static api_bool mock_GetControlDisplayPixelRatio(const_control_handle h,
                                                 double *ratio) {
  qDebug() << "[PCL Bridge] GetControlDisplayPixelRatio:" << h;
  if (ratio) {
    *ratio = 1.0;
  }
  return true;
}

static font_handle mock_CreateFontByFamily(api_handle /*hModule*/, int32 family,
                                          double ptSize) {
  QFont *qf = new QFont();
  if (ptSize > 0) {
    qf->setPointSizeF(ptSize);
  }
  qDebug() << "[PCL Bridge] CreateFontByFamily: family =" << family
           << "ptSize =" << ptSize << "->" << qf;
  return reinterpret_cast<font_handle>(qf);
}

static font_handle mock_CreateFontByFace(api_handle /*hModule*/,
                                        const char16_type *face, double ptSize) {
  QString faceStr =
      face ? QString::fromUtf16(reinterpret_cast<const char16_t *>(face))
           : QString();
  QFont *qf = new QFont(faceStr);
  if (ptSize > 0) {
    qf->setPointSizeF(ptSize);
  }
  qDebug() << "[PCL Bridge] CreateFontByFace: face =" << faceStr
           << "ptSize =" << ptSize << "->" << qf;
  return reinterpret_cast<font_handle>(qf);
}

static font_handle mock_CloneFont(api_handle /*hModule*/, const_font_handle f) {
  const QFont *src = reinterpret_cast<const QFont *>(f);
  QFont *qf = new QFont(src ? *src : QApplication::font());
  qDebug() << "[PCL Bridge] CloneFont: src =" << src << "->" << qf;
  return reinterpret_cast<font_handle>(qf);
}

static api_bool mock_GetFontFace(const_font_handle f, char16_type *face,
                                size_type *length) {
  const QFont *qf = reinterpret_cast<const QFont *>(f);
  QString faceStr = qf ? qf->family() : QApplication::font().family();
  if (!length)
    return false;
  std::u16string str16 = faceStr.toStdU16String();
  if (!face) {
    *length = str16.length();
    return true;
  }
  size_type copyLen =
      std::min(*length, static_cast<size_type>(str16.length()));
  std::memcpy(face, str16.c_str(), copyLen * sizeof(char16_type));
  face[copyLen] = 0;
  *length = copyLen;
  return true;
}

static void mock_SetFontFace(font_handle f, const char16_type *face) {
  QFont *qf = reinterpret_cast<QFont *>(f);
  QString str =
      face ? QString::fromUtf16(reinterpret_cast<const char16_t *>(face))
           : QString();
  qDebug() << "[PCL Bridge] SetFontFace: font =" << qf << "face =" << str;
  if (qf) {
    qf->setFamily(str);
  }
}

static int32 mock_GetFontPixelSize(const_font_handle f) {
  const QFont *qf = reinterpret_cast<const QFont *>(f);
  int32 sz = qf ? qf->pixelSize() : -1;
  qDebug() << "[PCL Bridge] GetFontPixelSize: font =" << qf << "->" << sz;
  return sz;
}

static void mock_SetFontPixelSize(font_handle f, int32 size) {
  QFont *qf = reinterpret_cast<QFont *>(f);
  qDebug() << "[PCL Bridge] SetFontPixelSize: font =" << qf
           << "size =" << size;
  if (qf && size > 0) {
    qf->setPixelSize(size);
  }
}

static void mock_GetFontPointSize(const_font_handle f, double *size) {
  const QFont *qf = reinterpret_cast<const QFont *>(f);
  double sz = qf ? qf->pointSizeF() : 10.0;
  qDebug() << "[PCL Bridge] GetFontPointSize: font =" << qf << "->" << sz;
  if (size) {
    *size = sz;
  }
}

static void mock_SetFontPointSize(font_handle f, double size) {
  QFont *qf = reinterpret_cast<QFont *>(f);
  qDebug() << "[PCL Bridge] SetFontPointSize: font =" << qf
           << "size =" << size;
  if (qf && size > 0) {
    qf->setPointSizeF(size);
  }
}

static int32 mock_GetFontWeight(const_font_handle f) {
  const QFont *qf = reinterpret_cast<const QFont *>(f);
  int32 weight = qf ? static_cast<int32>(qf->weight()) : 50;
  qDebug() << "[PCL Bridge] GetFontWeight: font =" << qf << "->" << weight;
  return weight;
}

static void mock_SetFontWeight(font_handle f, int32 weight) {
  QFont *qf = reinterpret_cast<QFont *>(f);
  qDebug() << "[PCL Bridge] SetFontWeight: font =" << qf
           << "weight =" << weight;
  if (qf) {
    qf->setWeight(static_cast<QFont::Weight>(qBound(1, weight, 1000)));
  }
}

static api_bool mock_GetFontItalic(const_font_handle f) {
  const QFont *qf = reinterpret_cast<const QFont *>(f);
  bool it = qf ? qf->italic() : false;
  qDebug() << "[PCL Bridge] GetFontItalic: font =" << qf << "->" << it;
  return it;
}

static void mock_SetFontItalic(font_handle f, api_bool italic) {
  QFont *qf = reinterpret_cast<QFont *>(f);
  qDebug() << "[PCL Bridge] SetFontItalic: font =" << qf
           << "italic =" << (bool)italic;
  if (qf) {
    qf->setItalic(italic != 0);
  }
}

static api_bool mock_GetFontUnderline(const_font_handle f) {
  const QFont *qf = reinterpret_cast<const QFont *>(f);
  bool u = qf ? qf->underline() : false;
  qDebug() << "[PCL Bridge] GetFontUnderline: font =" << qf << "->" << u;
  return u;
}

static void mock_SetFontUnderline(font_handle f, api_bool underline) {
  QFont *qf = reinterpret_cast<QFont *>(f);
  qDebug() << "[PCL Bridge] SetFontUnderline: font =" << qf
           << "underline =" << (bool)underline;
  if (qf) {
    qf->setUnderline(underline != 0);
  }
}

static api_bool mock_GetFontStrikeOut(const_font_handle f) {
  const QFont *qf = reinterpret_cast<const QFont *>(f);
  bool s = qf ? qf->strikeOut() : false;
  qDebug() << "[PCL Bridge] GetFontStrikeOut: font =" << qf << "->" << s;
  return s;
}

static void mock_SetFontStrikeOut(font_handle f, api_bool strikeOut) {
  QFont *qf = reinterpret_cast<QFont *>(f);
  qDebug() << "[PCL Bridge] SetFontStrikeOut: font =" << qf
           << "strikeOut =" << (bool)strikeOut;
  if (qf) {
    qf->setStrikeOut(strikeOut != 0);
  }
}

static int32 mock_GetFontAscent(const_font_handle f) {
  const QFont *qf = reinterpret_cast<const QFont *>(f);
  QFont font = qf ? *qf : QApplication::font();
  QFontMetrics fm(font);
  int32 a = fm.ascent();
  qDebug() << "[PCL Bridge] GetFontAscent: font =" << qf << "->" << a;
  return a;
}

static int32 mock_GetFontDescent(const_font_handle f) {
  const QFont *qf = reinterpret_cast<const QFont *>(f);
  QFont font = qf ? *qf : QApplication::font();
  QFontMetrics fm(font);
  int32 d = fm.descent();
  qDebug() << "[PCL Bridge] GetFontDescent: font =" << qf << "->" << d;
  return d;
}

static int32 mock_GetFontHeight(const_font_handle f) {
  const QFont *qf = reinterpret_cast<const QFont *>(f);
  QFont font = qf ? *qf : QApplication::font();
  QFontMetrics fm(font);
  int32 h = fm.height();
  qDebug() << "[PCL Bridge] GetFontHeight: font =" << qf << "->" << h;
  return h;
}

static int32 mock_GetFontLineSpacing(const_font_handle f) {
  const QFont *qf = reinterpret_cast<const QFont *>(f);
  QFont font = qf ? *qf : QApplication::font();
  QFontMetrics fm(font);
  int32 ls = fm.lineSpacing();
  qDebug() << "[PCL Bridge] GetFontLineSpacing: font =" << qf << "->" << ls;
  return ls;
}

static font_handle mock_GetControlFont(const_control_handle h) {
  const QWidget *w = reinterpret_cast<const QWidget *>(h);
  QFont font = w ? w->font() : QApplication::font();
  QFont *qf = new QFont(font);
  qDebug() << "[PCL Bridge] GetControlFont: widget =" << w << "->" << qf;
  return reinterpret_cast<font_handle>(qf);
}

static void mock_SetControlFont(control_handle h, const_font_handle f) {
  QWidget *w = reinterpret_cast<QWidget *>(h);
  const QFont *qf = reinterpret_cast<const QFont *>(f);
  qDebug() << "[PCL Bridge] SetControlFont: widget =" << w << "font =" << qf;
  if (w && qf) {
    w->setFont(*qf);
  }
}

static uint32 mock_GetControlTextColor(const_control_handle h) {
  const QWidget *w = reinterpret_cast<const QWidget *>(h);
  uint32 col =
      w ? w->palette().color(QPalette::WindowText).rgba() : 0xff000000;
  qDebug() << "[PCL Bridge] GetControlTextColor:" << w << "->"
           << QString::number(col, 16);
  return col;
}

static void mock_SetControlTextColor(control_handle h, uint32 color) {
  QWidget *w = reinterpret_cast<QWidget *>(h);
  qDebug() << "[PCL Bridge] SetControlTextColor:" << w
           << "color =" << QString::number(color, 16);
  if (w) {
    QPalette pal = w->palette();
    QColor c = QColor::fromRgba(color);
    pal.setColor(QPalette::WindowText, c);
    pal.setColor(QPalette::ButtonText, c);
    pal.setColor(QPalette::Text, c);
    w->setPalette(pal);
  }
}

static int32 mock_GetStringPixelWidth(const_font_handle f,
                                      const char16_type *text) {
  const QFont *qf = reinterpret_cast<const QFont *>(f);
  QFont font = qf ? *qf : QApplication::font();
  QFontMetrics fm(font);
  QString str =
      text ? QString::fromUtf16(reinterpret_cast<const char16_t *>(text))
           : QString();
  int32 w = fm.horizontalAdvance(str);
  qDebug() << "[PCL Bridge] GetStringPixelWidth: font =" << qf
           << "text =" << str << "->" << w;
  return w;
}

static int32 mock_GetComboBoxLength(const_control_handle h) {
  const QComboBox *cb = reinterpret_cast<const QComboBox *>(h);
  int32 len = cb ? cb->count() : 0;
  qDebug() << "[PCL Bridge] GetComboBoxLength:" << cb << "->" << len;
  return len;
}

static void mock_SetButtonChecked(control_handle h, uint32 checked) {
  QAbstractButton *btn = reinterpret_cast<QAbstractButton *>(h);
  qDebug() << "[PCL Bridge] SetButtonChecked:" << btn << "checked =" << checked;
  if (btn) {
    bool stateChangedInQt = (btn->isChecked() != (checked != 0));
    btn->setChecked(checked != 0);
    if (!stateChangedInQt) {
      QCheckBox *check = qobject_cast<QCheckBox *>(btn);
      if (check) {
        void *r = check->property("checkRoutine").value<void *>();
        void *rec = check->property("checkReceiver").value<void *>();
        void *snd = check->property("pclSender").value<void *>();
        if (r && snd) {
          auto callback = reinterpret_cast<pcl::button_check_event_routine>(r);
          callback(reinterpret_cast<control_handle>(snd),
                   reinterpret_cast<control_handle>(rec), checked ? 1 : 0);
        }
      }
    }
  }
}

static uint32 mock_GetButtonChecked(const_control_handle h) {
  const QAbstractButton *btn = reinterpret_cast<const QAbstractButton *>(h);
  uint32 val = btn ? (btn->isChecked() ? 1 : 0) : 0;
  qDebug() << "[PCL Bridge] GetButtonChecked:" << btn << "->" << val;
  return val;
}

static void mock_SetWindowTitle(control_handle h, const char16_type *title) {
  QWidget *w = reinterpret_cast<QWidget *>(h);
  QString str =
      title ? QString::fromUtf16(reinterpret_cast<const char16_t *>(title))
            : QString();
  qDebug() << "[PCL Bridge] SetWindowTitle:" << w << "title =" << str;
  if (w) {
    w->setWindowTitle(str);
  }
}

static void mock_SetWindowToolTip(control_handle h, const char16_type *text) {
  QWidget *w = reinterpret_cast<QWidget *>(h);
  QString str =
      text ? QString::fromUtf16(reinterpret_cast<const char16_t *>(text))
            : QString();
  qDebug() << "[PCL Bridge] SetWindowToolTip:" << w << "text =" << str;
  if (w) {
    w->setToolTip(str);
  }
}

static void mock_GetControlPosition(const_control_handle h, int32 *x,
                                     int32 *y) {
  const QWidget *w = reinterpret_cast<const QWidget *>(h);
  if (w && g_widgetToClient.count(const_cast<control_handle>(h)) > 0) {
    if (x)
      *x = w->x();
    if (y)
      *y = w->y();
  } else {
    if (x) *x = 0;
    if (y) *y = 0;
  }
  qDebug() << "[PCL Bridge] GetControlPosition:" << w << "->" << (x ? *x : 0)
           << "," << (y ? *y : 0);
}

static void mock_SetControlPosition(control_handle h, int32 x, int32 y) {
  QWidget *w = reinterpret_cast<QWidget *>(h);
  qDebug() << "[PCL Bridge] SetControlPosition:" << w << "x =" << x
           << "y =" << y;
  if (w) {
    w->move(x, y);
  }
}

static void mock_SetControlFocusStyle(control_handle h, int32 style) {
  QWidget *widget = reinterpret_cast<QWidget *>(h);
  qDebug() << "[PCL Bridge] SetControlFocusStyle:" << widget << "style =" << style;
}

static int32 mock_GetCharPixelWidth(const_font_handle f, int32 charCode) {
  const QFont *qf = reinterpret_cast<const QFont *>(f);
  QFont font = qf ? *qf : QApplication::font();
  QFontMetrics fm(font);
  QString str = QString(QChar(static_cast<char32_t>(charCode)));
  int32 w = fm.horizontalAdvance(str);
  qDebug() << "[PCL Bridge] GetCharPixelWidth: font =" << qf
           << "charCode =" << charCode << "->" << w;
  return w;
}

static void mock_SetSizerAlignment(sizer_handle s, sizer_handle childSizer,
                                    int32 alignment) {
  QBoxLayout *lay = reinterpret_cast<QBoxLayout *>(s);
  QLayout *childLay = reinterpret_cast<QLayout *>(childSizer);
  qDebug() << "[PCL Bridge] SetSizerAlignment: layout =" << lay
           << "child layout =" << childLay << "alignment =" << alignment;
  if (lay && childLay) {
    lay->setAlignment(childLay, Qt::Alignment(alignment));
  }
}

static void mock_SetSizerControlAlignment(sizer_handle s, control_handle c,
                                           int32 alignment) {
  QBoxLayout *lay = reinterpret_cast<QBoxLayout *>(s);
  QWidget *w = reinterpret_cast<QWidget *>(c);
  qDebug() << "[PCL Bridge] SetSizerControlAlignment: layout =" << lay
           << "widget =" << w << "alignment =" << alignment;
  if (lay && w) {
    lay->setAlignment(w, Qt::Alignment(alignment));
  }
}

static void mock_SetSizerStretchFactor(sizer_handle s, sizer_handle childSizer,
                                        int32 stretch) {
  QBoxLayout *lay = reinterpret_cast<QBoxLayout *>(s);
  QLayout *childLay = reinterpret_cast<QLayout *>(childSizer);
  qDebug() << "[PCL Bridge] SetSizerStretchFactor: layout =" << lay
           << "child layout =" << childLay << "stretch =" << stretch;
  if (lay && childLay) {
    lay->setStretchFactor(childLay, stretch);
  }
}

static void mock_SetSizerControlStretchFactor(sizer_handle s, control_handle c,
                                               int32 stretch) {
  QBoxLayout *lay = reinterpret_cast<QBoxLayout *>(s);
  QWidget *w = reinterpret_cast<QWidget *>(c);
  qDebug() << "[PCL Bridge] SetSizerControlStretchFactor: layout =" << lay
           << "widget =" << w << "stretch =" << stretch;
  if (lay && w) {
    lay->setStretchFactor(w, stretch);
  }
}

static void mock_GetControlMinSize(const_control_handle h, int32 *w, int32 *h_size) {
  const QWidget *widget = reinterpret_cast<const QWidget *>(h);
  if (widget) {
    if (w)
      *w = widget->minimumWidth();
    if (h_size)
      *h_size = widget->minimumHeight();
  } else {
    if (w)
      *w = 0;
    if (h_size)
      *h_size = 0;
  }
  qDebug() << "[PCL Bridge] GetControlMinSize:" << widget
           << "->" << (w ? *w : 0) << "," << (h_size ? *h_size : 0);
}

static void mock_GetControlMaxSize(const_control_handle h, int32 *w, int32 *h_size) {
  const QWidget *widget = reinterpret_cast<const QWidget *>(h);
  if (widget) {
    if (w)
      *w = widget->maximumWidth();
    if (h_size)
      *h_size = widget->maximumHeight();
  } else {
    if (w)
      *w = 0;
    if (h_size)
      *h_size = 0;
  }
  qDebug() << "[PCL Bridge] GetControlMaxSize:" << widget
           << "->" << (w ? *w : 0) << "," << (h_size ? *h_size : 0);
}

static void mock_SetControlSize(control_handle h, int32 w, int32 h_size) {
  QWidget *widget = reinterpret_cast<QWidget *>(h);
  qDebug() << "[PCL Bridge] SetControlSize:" << widget << "width =" << w
           << "height =" << h_size;
  if (widget) {
    if (w >= 0 && h_size >= 0) {
      widget->resize(w, h_size);
    } else if (w >= 0) {
      widget->resize(w, widget->height());
    } else if (h_size >= 0) {
      widget->resize(widget->width(), h_size);
    }
  }
}

static api_bool mock_GetControlVisible(const_control_handle h) {
  const QWidget *widget = reinterpret_cast<const QWidget *>(h);
  bool visible = widget ? widget->isVisible() : false;
  qDebug() << "[PCL Bridge] GetControlVisible:" << widget << "->" << visible;
  return visible;
}


static api_bool mock_GetControlResourcePixelRatio(const_control_handle /*h*/,
                                                  double *ratio) {
  if (ratio) {
    *ratio = 1.0;
    return true;
  }
  return false;
}

static control_handle mock_CreateViewList(api_handle /*hModule*/, api_handle client,
                                          control_handle parent, uint32 /*flags*/) {
  QWidget *parentWidget = reinterpret_cast<QWidget *>(parent);
  QComboBox *cb = new QComboBox(parentWidget);
  cb->addItem("Active Image View");
  control_handle ch = reinterpret_cast<control_handle>(cb);
  if (client)
    g_widgetToClient[ch] = client;
  qDebug() << "[PCL Bridge] CreateViewList (mocked as QComboBox): client ="
           << client << "parent =" << parentWidget << "-> QComboBox =" << cb;
  return ch;
}

static void mock_RegenerateViewList(control_handle h, api_bool /*mainViews*/,
                                    api_bool /*previews*/,
                                    api_bool /*realTimePreview*/) {
  qDebug() << "[PCL Bridge] RegenerateViewList:" << h;
}

static void mock_GetViewListContents(const_control_handle h,
                                     api_bool *mainViews, api_bool *previews,
                                     api_bool *realTimePreview) {
  qDebug() << "[PCL Bridge] GetViewListContents:" << h;
  if (mainViews)
    *mainViews = true;
  if (previews)
    *previews = false;
  if (realTimePreview)
    *realTimePreview = false;
}

static int32 mock_ExecuteDialog(control_handle h) {
  ::QDialog *dlg = reinterpret_cast<::QDialog *>(h);
  qDebug() << "[PCL Bridge] ExecuteDialog:" << dlg;
  if (dlg) {
    return dlg->exec();
  }
  return 0;
}

static api_bool mock_GetEditValid(const_control_handle h) {
  const ::QLineEdit *edit = reinterpret_cast<const ::QLineEdit *>(h);
  if (edit) {
    if (edit->validator()) {
      QString text = edit->text();
      int pos = 0;
      return edit->validator()->validate(text, pos) == QValidator::Acceptable;
    }
    return true;
  }
  return false;
}

static void mock_SetButtonDefaultEnabled(control_handle h, api_bool enable) {
  QPushButton *btn = reinterpret_cast<QPushButton *>(h);
  qDebug() << "[PCL Bridge] SetButtonDefaultEnabled:" << btn << (bool)enable;
  if (btn) {
    btn->setDefault(enable);
  }
}

static void mock_ReturnDialog(control_handle h, int32 result) {
  ::QDialog *dlg = reinterpret_cast<::QDialog *>(h);
  qDebug() << "[PCL Bridge] ReturnDialog:" << dlg << "result =" << result;
  if (dlg) {
    dlg->done(result);
  }
}


// ---------------------------------------------------------------------------
// File / directory picker dialogs
// ---------------------------------------------------------------------------

// Helper: convert a PCL char16_type* string (UTF-16) to a QString
static QString char16ToString(const char16_type *s) {
  if (!s)
    return {};
  return QString::fromUtf16(reinterpret_cast<const char16_t *>(s));
}

// Helper: write a QString back into a caller-owned char16_type buffer
static void stringToChar16(const QString &src, char16_type *dst) {
  if (!dst)
    return;
  const ushort *utf16 = src.utf16();
  int len = src.size();
  for (int i = 0; i < len; ++i)
    dst[i] = static_cast<char16_type>(utf16[i]);
  dst[len] = 0;
}

// Convert PCL "Name (*.ext *.ext2);;..." filters to Qt "Name (*.ext
// *.ext2);;..." (already compatible)
static QString pclFiltersToQt(const char16_type *filters) {
  return char16ToString(filters);
}

static api_bool
mock_ExecuteOpenFileDialog(char16_type *fileName, const char16_type *caption,
                           const char16_type *initialPath,
                           const char16_type *filters,
                           const char16_type * /*selectedExtension*/) {
  QString cap = char16ToString(caption);
  QString init = char16ToString(initialPath);
  QString filt = pclFiltersToQt(filters);
  qDebug() << "[PCL Bridge] ExecuteOpenFileDialog: caption =" << cap
           << "initial =" << init;
  QString chosen = QFileDialog::getOpenFileName(nullptr, cap, init, filt);
  qDebug() << "[PCL Bridge] ExecuteOpenFileDialog: chosen =" << chosen;
  if (chosen.isEmpty())
    return false;
  stringToChar16(chosen, fileName);
  // Verify write back by reading from the buffer
  QString verify = char16ToString(fileName);
  qDebug() << "[PCL Bridge] ExecuteOpenFileDialog: written to buffer ="
           << verify;
  return true;
}

static api_bool mock_ExecuteOpenMultipleFilesDialog(
    char16_type * /*firstFileName*/, ::file_enumeration_callback callback,
    void *callbackData, const char16_type *caption,
    const char16_type *initialPath, const char16_type *filters,
    const char16_type * /*selectedExtension*/) {
  QString cap = char16ToString(caption);
  QString init = char16ToString(initialPath);
  QString filt = pclFiltersToQt(filters);
  qDebug() << "[PCL Bridge] ExecuteOpenMultipleFilesDialog: caption =" << cap;
  QStringList chosen = QFileDialog::getOpenFileNames(nullptr, cap, init, filt);
  if (chosen.isEmpty())
    return false;
  for (const QString &path : chosen) {
    const ushort *utf16 = path.utf16();
    int len = path.size();
    std::vector<char16_type> buf(len + 1);
    for (int i = 0; i < len; ++i)
      buf[i] = static_cast<char16_type>(utf16[i]);
    buf[len] = 0;
    if (callback) {
      api_bool cont = callback(
          reinterpret_cast<const char16_type *>(buf.data()), callbackData);
      if (!cont)
        break;
    }
  }
  return true;
}

static api_bool mock_ExecuteSaveFileDialog(
    char16_type *filePath, const char16_type *caption,
    const char16_type *initialPath, const char16_type *filters,
    const char16_type * /*selectedExtension*/, api_bool /*overwritePrompt*/) {
  QString cap = char16ToString(caption);
  QString init = char16ToString(initialPath);
  QString filt = pclFiltersToQt(filters);
  qDebug() << "[PCL Bridge] ExecuteSaveFileDialog: caption =" << cap;
  QString chosen = QFileDialog::getSaveFileName(nullptr, cap, init, filt);
  if (chosen.isEmpty())
    return false;
  stringToChar16(chosen, filePath);
  return true;
}

static api_bool mock_ExecuteGetDirectoryDialog(char16_type *dirPath,
                                               const char16_type *caption,
                                               const char16_type *initialPath) {
  QString cap = char16ToString(caption);
  QString init = char16ToString(initialPath);
  qDebug() << "[PCL Bridge] ExecuteGetDirectoryDialog: caption =" << cap;
  QString chosen = QFileDialog::getExistingDirectory(nullptr, cap, init);
  if (chosen.isEmpty())
    return false;
  stringToChar16(chosen, dirPath);
  return true;
}



void bindPendingPCLInterfaceRoutines(api_handle hInterface) {
  auto pendIt = g_pendingInterfaceRoutines.find(hInterface);
  if (pendIt != g_pendingInterfaceRoutines.end()) {
    QWidget *targetWidget = nullptr;
    api_handle clientPtr = nullptr;
    getWidgetAndClientForHandle(hInterface, targetWidget, clientPtr);
    if (targetWidget) {
      if (pendIt->second.showRoutine) {
        std::cout << "[PCL Bridge] Binding pending showRoutine for hInterface to targetWidget = " << targetWidget << " sender = " << clientPtr << std::endl;
        targetWidget->setProperty("showRoutine", QVariant::fromValue(reinterpret_cast<void *>(pendIt->second.showRoutine)));
        targetWidget->setProperty("showReceiver", QVariant::fromValue(reinterpret_cast<void *>(pendIt->second.showReceiver)));
        targetWidget->setProperty("pclSender", QVariant::fromValue(clientPtr));
        static PCLEventFilter filter;
        targetWidget->installEventFilter(&filter);
      }
      if (pendIt->second.hideRoutine) {
        std::cout << "[PCL Bridge] Binding pending hideRoutine for hInterface to targetWidget = " << targetWidget << " sender = " << clientPtr << std::endl;
        targetWidget->setProperty("hideRoutine", QVariant::fromValue(reinterpret_cast<void *>(pendIt->second.hideRoutine)));
        targetWidget->setProperty("hideReceiver", QVariant::fromValue(reinterpret_cast<void *>(pendIt->second.hideReceiver)));
        targetWidget->setProperty("pclSender", QVariant::fromValue(clientPtr));
        static PCLEventFilter filter;
        targetWidget->installEventFilter(&filter);
      }
    }
  }
}

void firePCLInterfaceShowRoutine(api_handle hInterface) {
  QWidget *targetWidget = nullptr;
  api_handle clientPtr = nullptr;
  getWidgetAndClientForHandle(hInterface, targetWidget, clientPtr);
  if (targetWidget) {
    void *r = targetWidget->property("showRoutine").value<void *>();
    void *rec = targetWidget->property("showReceiver").value<void *>();
    void *snd = targetWidget->property("pclSender").value<void *>();
    if (r && snd) {
      std::cout << "[PCL Bridge] Explicitly firing top-level ShowEventRoutine post-import for sender = " << snd << std::endl;
      auto callback = reinterpret_cast<pcl::control_event_routine>(r);
      callback(reinterpret_cast<control_handle>(snd), reinterpret_cast<control_handle>(rec));
    }
    targetWidget->updateGeometry();
    if (targetWidget->layout()) {
      targetWidget->layout()->activate();
      targetWidget->layout()->update();
    }
    targetWidget->adjustSize();
  }
}

void registerPCLWidgetMockOverrides() {
  overridePCLStub("Control/CreateControl",
                  reinterpret_cast<void *>(mock_CreateControl));
  overridePCLStub("Control/SetControlParent",
                  reinterpret_cast<void *>(mock_SetControlParent));
  overridePCLStub("Control/SetControlSizer",
                  reinterpret_cast<void *>(mock_SetControlSizer));
  overridePCLStub("Control/SetControlMinSize",
                  reinterpret_cast<void *>(mock_SetControlMinSize));
  overridePCLStub("Control/SetControlMaxSize",
                  reinterpret_cast<void *>(mock_SetControlMaxSize));
  overridePCLStub("Control/AdjustControlToContents",
                  reinterpret_cast<void *>(mock_AdjustControlToContents));
  overridePCLStub("Control/GetClientRect",
                  reinterpret_cast<void *>(mock_GetClientRect));
  overridePCLStub("Control/SetControlFixedSize",
                  reinterpret_cast<void *>(mock_SetControlFixedSize));
  overridePCLStub("Control/GetControlDisplayPixelRatio",
                  reinterpret_cast<void *>(mock_GetControlDisplayPixelRatio));
  overridePCLStub("Control/SetControlBackgroundColor",
                  reinterpret_cast<void *>(mock_SetControlBackgroundColor));
  overridePCLStub("Control/GetControlFont",
                  reinterpret_cast<void *>(mock_GetControlFont));
  overridePCLStub("Control/SetControlFont",
                  reinterpret_cast<void *>(mock_SetControlFont));
  overridePCLStub("Control/GetControlTextColor",
                  reinterpret_cast<void *>(mock_GetControlTextColor));
  overridePCLStub("Control/SetControlTextColor",
                  reinterpret_cast<void *>(mock_SetControlTextColor));
  overridePCLStub("Control/SetWindowTitle",
                  reinterpret_cast<void *>(mock_SetWindowTitle));
  overridePCLStub("Control/SetWindowToolTip",
                  reinterpret_cast<void *>(mock_SetWindowToolTip));
  overridePCLStub("Control/GetControlPosition",
                  reinterpret_cast<void *>(mock_GetControlPosition));
  overridePCLStub("Control/SetControlPosition",
                  reinterpret_cast<void *>(mock_SetControlPosition));
  overridePCLStub("Control/SetControlVisible",
                  reinterpret_cast<void *>(mock_SetControlVisible));
  overridePCLStub("Control/SetControlEnabled",
                  reinterpret_cast<void *>(mock_SetControlEnabled));
  overridePCLStub("Control/EnsureControlLayoutUpdated",
                  reinterpret_cast<void *>(mock_EnsureControlLayoutUpdated));
  overridePCLStub("Control/SetControlFocusStyle",
                  reinterpret_cast<void *>(mock_SetControlFocusStyle));
  overridePCLStub("Font/CreateFontByFamily",
                  reinterpret_cast<void *>(mock_CreateFontByFamily));
  overridePCLStub("Font/CreateFontByFace",
                  reinterpret_cast<void *>(mock_CreateFontByFace));
  overridePCLStub("Font/CloneFont",
                  reinterpret_cast<void *>(mock_CloneFont));
  overridePCLStub("Font/GetFontFace",
                  reinterpret_cast<void *>(mock_GetFontFace));
  overridePCLStub("Font/SetFontFace",
                  reinterpret_cast<void *>(mock_SetFontFace));
  overridePCLStub("Font/GetFontPixelSize",
                  reinterpret_cast<void *>(mock_GetFontPixelSize));
  overridePCLStub("Font/SetFontPixelSize",
                  reinterpret_cast<void *>(mock_SetFontPixelSize));
  overridePCLStub("Font/GetFontPointSize",
                  reinterpret_cast<void *>(mock_GetFontPointSize));
  overridePCLStub("Font/SetFontPointSize",
                  reinterpret_cast<void *>(mock_SetFontPointSize));
  overridePCLStub("Font/GetFontWeight",
                  reinterpret_cast<void *>(mock_GetFontWeight));
  overridePCLStub("Font/SetFontWeight",
                  reinterpret_cast<void *>(mock_SetFontWeight));
  overridePCLStub("Font/GetFontItalic",
                  reinterpret_cast<void *>(mock_GetFontItalic));
  overridePCLStub("Font/SetFontItalic",
                  reinterpret_cast<void *>(mock_SetFontItalic));
  overridePCLStub("Font/GetFontUnderline",
                  reinterpret_cast<void *>(mock_GetFontUnderline));
  overridePCLStub("Font/SetFontUnderline",
                  reinterpret_cast<void *>(mock_SetFontUnderline));
  overridePCLStub("Font/GetFontStrikeOut",
                  reinterpret_cast<void *>(mock_GetFontStrikeOut));
  overridePCLStub("Font/SetFontStrikeOut",
                  reinterpret_cast<void *>(mock_SetFontStrikeOut));
  overridePCLStub("Font/GetFontAscent",
                  reinterpret_cast<void *>(mock_GetFontAscent));
  overridePCLStub("Font/GetFontDescent",
                  reinterpret_cast<void *>(mock_GetFontDescent));
  overridePCLStub("Font/GetFontHeight",
                  reinterpret_cast<void *>(mock_GetFontHeight));
  overridePCLStub("Font/GetFontLineSpacing",
                  reinterpret_cast<void *>(mock_GetFontLineSpacing));
  overridePCLStub("Font/GetStringPixelWidth",
                  reinterpret_cast<void *>(mock_GetStringPixelWidth));
  overridePCLStub("Font/GetCharPixelWidth",
                  reinterpret_cast<void *>(mock_GetCharPixelWidth));
  overridePCLStub("Sizer/SetSizerAlignment",
                  reinterpret_cast<void *>(mock_SetSizerAlignment));
  overridePCLStub("Sizer/SetSizerControlAlignment",
                  reinterpret_cast<void *>(mock_SetSizerControlAlignment));
  overridePCLStub("Sizer/SetSizerStretchFactor",
                  reinterpret_cast<void *>(mock_SetSizerStretchFactor));
  overridePCLStub("Sizer/SetSizerControlStretchFactor",
                  reinterpret_cast<void *>(mock_SetSizerControlStretchFactor));
  overridePCLStub("Control/GetControlMinSize",
                  reinterpret_cast<void *>(mock_GetControlMinSize));
  overridePCLStub("Control/GetControlMaxSize",
                  reinterpret_cast<void *>(mock_GetControlMaxSize));
  overridePCLStub("Control/SetControlSize",
                  reinterpret_cast<void *>(mock_SetControlSize));
  overridePCLStub("Control/GetControlVisible",
                  reinterpret_cast<void *>(mock_GetControlVisible));
  overridePCLStub("Control/SetChildControlToFocus",
                  reinterpret_cast<void *>(mock_SetChildControlToFocus));
  overridePCLStub("Control/SetChildCreateEventRoutine",
                  reinterpret_cast<void *>(mock_SetEventRoutine));
  overridePCLStub("Control/SetChildDestroyEventRoutine",
                  reinterpret_cast<void *>(mock_SetEventRoutine));
  overridePCLStub("Control/SetCloseEventRoutine",
                  reinterpret_cast<void *>(mock_SetEventRoutine));
  overridePCLStub("Control/SetDestroyEventRoutine",
                  reinterpret_cast<void *>(mock_SetEventRoutine));
  overridePCLStub("Control/SetEnterEventRoutine",
                  reinterpret_cast<void *>(mock_SetEventRoutine));
  overridePCLStub("Control/SetFileDragEventRoutine",
                  reinterpret_cast<void *>(mock_SetEventRoutine));
  overridePCLStub("Control/SetFileDropEventRoutine",
                  reinterpret_cast<void *>(mock_SetEventRoutine));
  overridePCLStub("Control/SetGetFocusEventRoutine",
                  reinterpret_cast<void *>(mock_SetEventRoutine));
  overridePCLStub("Control/SetHideEventRoutine",
                  reinterpret_cast<void *>(mock_SetHideEventRoutine));
  overridePCLStub("Control/SetKeyPressEventRoutine",
                  reinterpret_cast<void *>(mock_SetEventRoutine));
  overridePCLStub("Control/SetKeyReleaseEventRoutine",
                  reinterpret_cast<void *>(mock_SetEventRoutine));
  overridePCLStub("Control/SetLeaveEventRoutine",
                  reinterpret_cast<void *>(mock_SetEventRoutine));
  overridePCLStub("Control/SetLoseFocusEventRoutine",
                  reinterpret_cast<void *>(mock_SetEventRoutine));
  overridePCLStub("Control/SetMouseDoubleClickEventRoutine",
                  reinterpret_cast<void *>(mock_SetEventRoutine));
  overridePCLStub("Control/SetMouseMoveEventRoutine",
                  reinterpret_cast<void *>(mock_SetEventRoutine));
  overridePCLStub("Control/SetMousePressEventRoutine",
                  reinterpret_cast<void *>(mock_SetEventRoutine));
  overridePCLStub("Control/SetMouseReleaseEventRoutine",
                  reinterpret_cast<void *>(mock_SetEventRoutine));
  overridePCLStub("Control/SetMoveEventRoutine",
                  reinterpret_cast<void *>(mock_SetEventRoutine));
  overridePCLStub("Control/SetPaintEventRoutine",
                  reinterpret_cast<void *>(mock_SetEventRoutine));
  overridePCLStub("Control/SetResizeEventRoutine",
                  reinterpret_cast<void *>(mock_SetEventRoutine));
  overridePCLStub("Control/SetShowEventRoutine",
                  reinterpret_cast<void *>(mock_SetShowEventRoutine));
  overridePCLStub("Control/SetViewDragEventRoutine",
                  reinterpret_cast<void *>(mock_SetEventRoutine));
  overridePCLStub("Control/SetViewDropEventRoutine",
                  reinterpret_cast<void *>(mock_SetEventRoutine));
  overridePCLStub("Control/SetWheelEventRoutine",
                  reinterpret_cast<void *>(mock_SetEventRoutine));
  overridePCLStub("Control/GetFrameRect", reinterpret_cast<void *>(mock_GetFrameRect));
  overridePCLStub("Control/SetClientRect", reinterpret_cast<void *>(mock_SetClientRect));
  overridePCLStub("Control/GetControlExpansionEnabled", reinterpret_cast<void *>(mock_GetControlExpansionEnabled));
  overridePCLStub("Control/SetControlExpansionEnabled", reinterpret_cast<void *>(mock_SetControlExpansionEnabled));
  overridePCLStub("Control/GetControlUnderMouseStatus", reinterpret_cast<void *>(mock_GetControlUnderMouseStatus));
  overridePCLStub("Control/BringControlToFront", reinterpret_cast<void *>(mock_BringControlToFront));
  overridePCLStub("Control/SendControlToBack", reinterpret_cast<void *>(mock_SendControlToBack));
  overridePCLStub("Control/StackControls", reinterpret_cast<void *>(mock_StackControls));
  overridePCLStub("Control/GetControlSizer", reinterpret_cast<void *>(mock_GetControlSizer));
  overridePCLStub("Control/GlobalToLocal", reinterpret_cast<void *>(mock_GlobalToLocal));
  overridePCLStub("Control/LocalToGlobal", reinterpret_cast<void *>(mock_LocalToGlobal));
  overridePCLStub("Control/ParentToLocal", reinterpret_cast<void *>(mock_ParentToLocal));
  overridePCLStub("Control/LocalToParent", reinterpret_cast<void *>(mock_LocalToParent));
  overridePCLStub("Control/ControlToLocal", reinterpret_cast<void *>(mock_ControlToLocal));
  overridePCLStub("Control/LocalToControl", reinterpret_cast<void *>(mock_LocalToControl));
  overridePCLStub("Control/GetChildByPos", reinterpret_cast<void *>(mock_GetChildByPos));
  overridePCLStub("Control/GetChildrenRect", reinterpret_cast<void *>(mock_GetChildrenRect));
  overridePCLStub("Control/GetControlAncestry", reinterpret_cast<void *>(mock_GetControlAncestry));
  overridePCLStub("Control/GetControlParent", reinterpret_cast<void *>(mock_GetControlParent));
  overridePCLStub("Control/GetControlWindow", reinterpret_cast<void *>(mock_GetControlWindow));
  overridePCLStub("Control/GetControlEnabled", reinterpret_cast<void *>(mock_GetControlEnabled));
  overridePCLStub("Control/GetControlMouseTrackingEnabled", reinterpret_cast<void *>(mock_GetControlMouseTrackingEnabled));
  overridePCLStub("Control/SetControlMouseTrackingEnabled", reinterpret_cast<void *>(mock_SetControlMouseTrackingEnabled));
  overridePCLStub("Control/GetControlVisibleRect", reinterpret_cast<void *>(mock_GetControlVisibleRect));
  overridePCLStub("Control/GetWindowState", reinterpret_cast<void *>(mock_GetWindowState));
  overridePCLStub("Control/ActivateWindow", reinterpret_cast<void *>(mock_ActivateWindow));
  overridePCLStub("Control/GetControlFocus", reinterpret_cast<void *>(mock_GetControlFocus));
  overridePCLStub("Control/SetControlFocus", reinterpret_cast<void *>(mock_SetControlFocus));
  overridePCLStub("Control/GetFocusChildControl", reinterpret_cast<void *>(mock_GetFocusChildControl));
  overridePCLStub("Control/GetChildControlToFocus", reinterpret_cast<void *>(mock_GetChildControlToFocus));
  overridePCLStub("Control/GetNextSiblingControlToFocus", reinterpret_cast<void *>(mock_GetNextSiblingControlToFocus));
  overridePCLStub("Control/SetNextSiblingControlToFocus", reinterpret_cast<void *>(mock_SetNextSiblingControlToFocus));
  overridePCLStub("Control/GetControlUpdatesEnabled", reinterpret_cast<void *>(mock_GetControlUpdatesEnabled));
  overridePCLStub("Control/SetControlUpdatesEnabled", reinterpret_cast<void *>(mock_SetControlUpdatesEnabled));
  overridePCLStub("Control/UpdateControl", reinterpret_cast<void *>(mock_UpdateControl));
  overridePCLStub("Control/UpdateControlRect", reinterpret_cast<void *>(mock_UpdateControlRect));
  overridePCLStub("Control/RepaintControl", reinterpret_cast<void *>(mock_RepaintControl));
  overridePCLStub("Control/RepaintControlRect", reinterpret_cast<void *>(mock_RepaintControlRect));
  overridePCLStub("Control/RestyleControl", reinterpret_cast<void *>(mock_RestyleControl));
  overridePCLStub("Control/ScrollControl", reinterpret_cast<void *>(mock_ScrollControl));
  overridePCLStub("Control/ScrollControlRect", reinterpret_cast<void *>(mock_ScrollControlRect));
  overridePCLStub("Control/GetControlCursor", reinterpret_cast<void *>(mock_GetControlCursor));
  overridePCLStub("Control/SetControlCursor", reinterpret_cast<void *>(mock_SetControlCursor));
  overridePCLStub("Control/SetControlCursorToParent", reinterpret_cast<void *>(mock_SetControlCursorToParent));
  overridePCLStub("Control/GetControlStyleSheet", reinterpret_cast<void *>(mock_GetControlStyleSheet));
  overridePCLStub("Control/SetControlStyleSheet", reinterpret_cast<void *>(mock_SetControlStyleSheet));
  overridePCLStub("Control/GetControlBackgroundColor", reinterpret_cast<void *>(mock_GetControlBackgroundColor));
  overridePCLStub("Control/GetControlForegroundColor", reinterpret_cast<void *>(mock_GetControlForegroundColor));
  overridePCLStub("Control/SetControlForegroundColor", reinterpret_cast<void *>(mock_SetControlForegroundColor));
  overridePCLStub("Control/GetControlCanvasColor", reinterpret_cast<void *>(mock_GetControlCanvasColor));
  overridePCLStub("Control/SetControlCanvasColor", reinterpret_cast<void *>(mock_SetControlCanvasColor));
  overridePCLStub("Control/GetControlAlternateCanvasColor", reinterpret_cast<void *>(mock_GetControlAlternateCanvasColor));
  overridePCLStub("Control/SetControlAlternateCanvasColor", reinterpret_cast<void *>(mock_SetControlAlternateCanvasColor));
  overridePCLStub("Control/GetControlButtonColor", reinterpret_cast<void *>(mock_GetControlButtonColor));
  overridePCLStub("Control/SetControlButtonColor", reinterpret_cast<void *>(mock_SetControlButtonColor));
  overridePCLStub("Control/GetControlButtonTextColor", reinterpret_cast<void *>(mock_GetControlButtonTextColor));
  overridePCLStub("Control/SetControlButtonTextColor", reinterpret_cast<void *>(mock_SetControlButtonTextColor));
  overridePCLStub("Control/GetControlHighlightColor", reinterpret_cast<void *>(mock_GetControlHighlightColor));
  overridePCLStub("Control/SetControlHighlightColor", reinterpret_cast<void *>(mock_SetControlHighlightColor));
  overridePCLStub("Control/GetControlHighlightedTextColor", reinterpret_cast<void *>(mock_GetControlHighlightedTextColor));
  overridePCLStub("Control/SetControlHighlightedTextColor", reinterpret_cast<void *>(mock_SetControlHighlightedTextColor));
  overridePCLStub("Control/GetWindowOpacity", reinterpret_cast<void *>(mock_GetWindowOpacity));
  overridePCLStub("Control/SetWindowOpacity", reinterpret_cast<void *>(mock_SetWindowOpacity));
  overridePCLStub("Control/GetInfoText", reinterpret_cast<void *>(mock_GetInfoText));
  overridePCLStub("Control/SetInfoText", reinterpret_cast<void *>(mock_SetInfoText));
  overridePCLStub("Control/GetRealTimePreviewActive", reinterpret_cast<void *>(mock_GetRealTimePreviewActive));
  overridePCLStub("Control/SetRealTimePreviewActive", reinterpret_cast<void *>(mock_SetRealTimePreviewActive));
  overridePCLStub("Control/GetTrackViewActive", reinterpret_cast<void *>(mock_GetTrackViewActive));
  overridePCLStub("Control/SetTrackViewActive", reinterpret_cast<void *>(mock_SetTrackViewActive));
  overridePCLStub("Control/GetWindowToolTip", reinterpret_cast<void *>(mock_GetWindowToolTip));
  overridePCLStub("Control/GetControlDevicePixelRatio", reinterpret_cast<void *>(mock_GetControlDevicePixelRatio));
  overridePCLStub("Sizer/GetSizerParentControl", reinterpret_cast<void *>(mock_GetSizerParentControl));
  overridePCLStub("Sizer/GetSizerOrientation", reinterpret_cast<void *>(mock_GetSizerOrientation));
  overridePCLStub("Sizer/GetSizerCount", reinterpret_cast<void *>(mock_GetSizerCount));
  overridePCLStub("Sizer/GetSizerIndex", reinterpret_cast<void *>(mock_GetSizerIndex));
  overridePCLStub("Sizer/GetSizerControlIndex", reinterpret_cast<void *>(mock_GetSizerControlIndex));
  overridePCLStub("Sizer/RemoveSizer", reinterpret_cast<void *>(mock_RemoveSizer));
  overridePCLStub("Sizer/RemoveSizerControl", reinterpret_cast<void *>(mock_RemoveSizerControl));
  overridePCLStub("Sizer/GetSizerMargin", reinterpret_cast<void *>(mock_GetSizerMargin));
  overridePCLStub("Sizer/GetSizerSpacing", reinterpret_cast<void *>(mock_GetSizerSpacing));
  overridePCLStub("Sizer/GetSizerResourcePixelRatio", reinterpret_cast<void *>(mock_GetSizerResourcePixelRatio));
  overridePCLStub("Sizer/GetSizerDevicePixelRatio", reinterpret_cast<void *>(mock_GetSizerDevicePixelRatio));
  overridePCLStub("Dialog/OpenDialog", reinterpret_cast<void *>(mock_OpenDialog));
  overridePCLStub("Dialog/GetDialogResizable", reinterpret_cast<void *>(mock_GetDialogResizable));
  overridePCLStub("Dialog/SetDialogResizable", reinterpret_cast<void *>(mock_SetDialogResizable));
  overridePCLStub("Frame/CreateFrame", reinterpret_cast<void *>(mock_CreateFrame));
  overridePCLStub("Frame/GetFrameStyle", reinterpret_cast<void *>(mock_GetFrameStyle));
  overridePCLStub("Frame/SetFrameStyle", reinterpret_cast<void *>(mock_SetFrameStyle));
  overridePCLStub("Frame/GetFrameLineWidth", reinterpret_cast<void *>(mock_GetFrameLineWidth));
  overridePCLStub("Frame/SetFrameLineWidth", reinterpret_cast<void *>(mock_SetFrameLineWidth));
  overridePCLStub("Frame/GetFrameBorderWidth", reinterpret_cast<void *>(mock_GetFrameBorderWidth));
  overridePCLStub("GroupBox/GetGroupBoxTitle", reinterpret_cast<void *>(mock_GetGroupBoxTitle));
  overridePCLStub("GroupBox/SetGroupBoxTitle", reinterpret_cast<void *>(mock_SetGroupBoxTitle));
  overridePCLStub("GroupBox/GetGroupBoxCheckable", reinterpret_cast<void *>(mock_GetGroupBoxCheckable));
  overridePCLStub("GroupBox/SetGroupBoxCheckable", reinterpret_cast<void *>(mock_SetGroupBoxCheckable));
  overridePCLStub("GroupBox/GetGroupBoxChecked", reinterpret_cast<void *>(mock_GetGroupBoxChecked));
  overridePCLStub("GroupBox/SetGroupBoxChecked", reinterpret_cast<void *>(mock_SetGroupBoxChecked));
  overridePCLStub("TabBox/CreateTabBox", reinterpret_cast<void *>(mock_CreateTabBox));
  overridePCLStub("TabBox/GetTabBoxLength", reinterpret_cast<void *>(mock_GetTabBoxLength));
  overridePCLStub("TabBox/GetTabBoxCurrentPageIndex", reinterpret_cast<void *>(mock_GetTabBoxCurrentPageIndex));
  overridePCLStub("TabBox/SetTabBoxCurrentPageIndex", reinterpret_cast<void *>(mock_SetTabBoxCurrentPageIndex));
  overridePCLStub("TabBox/GetTabBoxPageByIndex", reinterpret_cast<void *>(mock_GetTabBoxPageByIndex));
  overridePCLStub("TabBox/InsertTabBoxPage", reinterpret_cast<void *>(mock_InsertTabBoxPage));
  overridePCLStub("TabBox/RemoveTabBoxPage", reinterpret_cast<void *>(mock_RemoveTabBoxPage));
  overridePCLStub("TabBox/GetTabBoxPosition", reinterpret_cast<void *>(mock_GetTabBoxPosition));
  overridePCLStub("TabBox/SetTabBoxPosition", reinterpret_cast<void *>(mock_SetTabBoxPosition));
  overridePCLStub("TabBox/GetTabBoxPageEnabled", reinterpret_cast<void *>(mock_GetTabBoxPageEnabled));
  overridePCLStub("TabBox/SetTabBoxPageEnabled", reinterpret_cast<void *>(mock_SetTabBoxPageEnabled));
  overridePCLStub("TabBox/GetTabBoxPageLabel", reinterpret_cast<void *>(mock_GetTabBoxPageLabel));
  overridePCLStub("TabBox/SetTabBoxPageLabel", reinterpret_cast<void *>(mock_SetTabBoxPageLabel));
  overridePCLStub("Button/CreateRadioButton", reinterpret_cast<void *>(mock_CreateRadioButton));
  overridePCLStub("Button/GetButtonText", reinterpret_cast<void *>(mock_GetButtonText));
  overridePCLStub("Button/SetButtonText", reinterpret_cast<void *>(mock_SetButtonText));
  overridePCLStub("Button/GetButtonPushed", reinterpret_cast<void *>(mock_GetButtonPushed));
  overridePCLStub("Button/SetButtonPushed", reinterpret_cast<void *>(mock_SetButtonPushed));
  overridePCLStub("Button/GetButtonDefaultEnabled", reinterpret_cast<void *>(mock_GetButtonDefaultEnabled));
  overridePCLStub("Edit/CreateEdit", reinterpret_cast<void *>(mock_CreateEdit));
  overridePCLStub("Edit/GetEditText", reinterpret_cast<void *>(mock_GetEditText));
  overridePCLStub("Edit/SetEditText", reinterpret_cast<void *>(mock_SetEditText));
  overridePCLStub("Edit/GetEditReadOnly", reinterpret_cast<void *>(mock_GetEditReadOnly));
  overridePCLStub("Edit/SetEditReadOnly", reinterpret_cast<void *>(mock_SetEditReadOnly));
  overridePCLStub("Edit/GetEditCaretPosition", reinterpret_cast<void *>(mock_GetEditCaretPosition));
  overridePCLStub("TextBox/CreateTextBox", reinterpret_cast<void *>(mock_CreateTextBox));
  overridePCLStub("TextBox/GetTextBoxText", reinterpret_cast<void *>(mock_GetTextBoxText));
  overridePCLStub("TextBox/SetTextBoxText", reinterpret_cast<void *>(mock_SetTextBoxText));
  overridePCLStub("ComboBox/CreateComboBox", reinterpret_cast<void *>(mock_CreateComboBox));
  overridePCLStub("ComboBox/GetComboBoxCurrentItem", reinterpret_cast<void *>(mock_GetComboBoxCurrentItem));
  overridePCLStub("ComboBox/SetComboBoxCurrentItem", reinterpret_cast<void *>(mock_SetComboBoxCurrentItem));
  overridePCLStub("ComboBox/InsertComboBoxItem", reinterpret_cast<void *>(mock_InsertComboBoxItem));
  overridePCLStub("ComboBox/RemoveComboBoxItem", reinterpret_cast<void *>(mock_RemoveComboBoxItem));
  overridePCLStub("ComboBox/ClearComboBox", reinterpret_cast<void *>(mock_ClearComboBox));
  overridePCLStub("Slider/CreateSlider", reinterpret_cast<void *>(mock_CreateSlider));
  overridePCLStub("Slider/GetSliderValue", reinterpret_cast<void *>(mock_GetSliderValue));
  overridePCLStub("Slider/SetSliderValue", reinterpret_cast<void *>(mock_SetSliderValue));
  overridePCLStub("Slider/GetSliderRange", reinterpret_cast<void *>(mock_GetSliderRange));
  overridePCLStub("Slider/SetSliderRange", reinterpret_cast<void *>(mock_SetSliderRange));
  overridePCLStub("SpinBox/CreateSpinBox", reinterpret_cast<void *>(mock_CreateSpinBox));
  overridePCLStub("SpinBox/GetSpinBoxValue", reinterpret_cast<void *>(mock_GetSpinBoxValue));
  overridePCLStub("SpinBox/SetSpinBoxValue", reinterpret_cast<void *>(mock_SetSpinBoxValue));
  overridePCLStub("SpinBox/GetSpinBoxRange", reinterpret_cast<void *>(mock_GetSpinBoxRange));
  overridePCLStub("SpinBox/SetSpinBoxRange", reinterpret_cast<void *>(mock_SetSpinBoxRange));
  overridePCLStub("Label/CreateLabel", reinterpret_cast<void *>(mock_CreateLabel));
  overridePCLStub("Label/GetLabelText", reinterpret_cast<void *>(mock_GetLabelText));
  overridePCLStub("Label/SetLabelText", reinterpret_cast<void *>(mock_SetLabelText));
  overridePCLStub("BitmapBox/CreateBitmapBox", reinterpret_cast<void *>(mock_CreateBitmapBox));
  overridePCLStub("TreeBox/CreateTreeBox", reinterpret_cast<void *>(mock_CreateTreeBox));
  overridePCLStub("TreeBox/GetTreeBoxChildCount", reinterpret_cast<void *>(mock_GetTreeBoxChildCount));
  overridePCLStub("TreeBox/ClearTreeBox", reinterpret_cast<void *>(mock_ClearTreeBox));
  overridePCLStub("ScrollBox/CreateScrollBox", reinterpret_cast<void *>(mock_CreateScrollBox));
  overridePCLStub("Dialog/CreateDialog",
                  reinterpret_cast<void *>(mock_CreateDialog));
  overridePCLStub("Sizer/CreateSizer",
                  reinterpret_cast<void *>(mock_CreateSizer));
  overridePCLStub("Sizer/InsertSizerControl",
                  reinterpret_cast<void *>(mock_InsertSizerControl));
  overridePCLStub("Sizer/InsertSizer",
                  reinterpret_cast<void *>(mock_InsertSizer));
  overridePCLStub("Sizer/InsertSizerSpacing",
                  reinterpret_cast<void *>(mock_InsertSizerSpacing));
  overridePCLStub("Sizer/InsertSizerStretch",
                  reinterpret_cast<void *>(mock_InsertSizerStretch));
  overridePCLStub("Sizer/SetSizerMargin",
                  reinterpret_cast<void *>(mock_SetSizerMargin));
  overridePCLStub("Sizer/SetSizerSpacing",
                  reinterpret_cast<void *>(mock_SetSizerSpacing));
  overridePCLStub("Sizer/GetSizerDisplayPixelRatio",
                  reinterpret_cast<void *>(mock_GetSizerDisplayPixelRatio));
  overridePCLStub("GroupBox/CreateGroupBox",
                  reinterpret_cast<void *>(mock_CreateGroupBox));
  overridePCLStub("GroupBox/SetGroupBoxCheckEventRoutine",
                  reinterpret_cast<void *>(mock_SetEventRoutine));
  overridePCLStub("Button/CreatePushButton",
                  reinterpret_cast<void *>(mock_CreatePushButton));
  overridePCLStub("Button/CreateToolButton",
                  reinterpret_cast<void *>(mock_CreateToolButton));
  overridePCLStub("Button/SetToolButtonCheckable",
                  reinterpret_cast<void *>(mock_SetToolButtonCheckable));
  overridePCLStub("Button/GetToolButtonCheckable",
                  reinterpret_cast<void *>(mock_GetToolButtonCheckable));
  overridePCLStub("Button/CreateCheckBox",
                  reinterpret_cast<void *>(mock_CreateCheckBox));
  overridePCLStub("Button/SetButtonText",
                  reinterpret_cast<void *>(mock_SetButtonText));
  overridePCLStub("Button/SetButtonCheckEventRoutine",
                  reinterpret_cast<void *>(mock_SetButtonCheckEventRoutine));
  overridePCLStub("Button/SetButtonChecked",
                  reinterpret_cast<void *>(mock_SetButtonChecked));
  overridePCLStub("Button/GetButtonChecked",
                  reinterpret_cast<void *>(mock_GetButtonChecked));
  overridePCLStub("Button/SetButtonClickEventRoutine",
                  reinterpret_cast<void *>(mock_SetButtonClickEventRoutine));
  overridePCLStub("Button/SetButtonPressEventRoutine",
                  reinterpret_cast<void *>(mock_SetEventRoutine));
  overridePCLStub("Button/SetButtonReleaseEventRoutine",
                  reinterpret_cast<void *>(mock_SetEventRoutine));
  overridePCLStub("ComboBox/CreateComboBox",
                  reinterpret_cast<void *>(mock_CreateComboBox));
  overridePCLStub("ComboBox/InsertComboBoxItem",
                  reinterpret_cast<void *>(mock_InsertComboBoxItem));
  overridePCLStub("ComboBox/ClearComboBox",
                  reinterpret_cast<void *>(mock_ClearComboBox));
  overridePCLStub("ComboBox/SetComboBoxCurrentItem",
                  reinterpret_cast<void *>(mock_SetComboBoxCurrentItem));
  overridePCLStub("ComboBox/GetComboBoxCurrentItem",
                  reinterpret_cast<void *>(mock_GetComboBoxCurrentItem));
  overridePCLStub("ComboBox/SetComboBoxEditTextUpdatedEventRoutine",
                  reinterpret_cast<void *>(mock_SetEventRoutine));
  overridePCLStub("ComboBox/SetComboBoxItemHighlightedEventRoutine",
                  reinterpret_cast<void *>(mock_SetEventRoutine));
  overridePCLStub(
      "ComboBox/SetComboBoxItemSelectedEventRoutine",
      reinterpret_cast<void *>(mock_SetComboBoxItemSelectedEventRoutine));
  overridePCLStub("ComboBox/GetComboBoxLength",
                  reinterpret_cast<void *>(mock_GetComboBoxLength));
  overridePCLStub("SpinBox/CreateSpinBox",
                  reinterpret_cast<void *>(mock_CreateSpinBox));
  overridePCLStub("SpinBox/SetSpinBoxRange",
                  reinterpret_cast<void *>(mock_SetSpinBoxRange));
  overridePCLStub("SpinBox/SetSpinBoxValue",
                  reinterpret_cast<void *>(mock_SetSpinBoxValue));
  overridePCLStub("SpinBox/GetSpinBoxValue",
                  reinterpret_cast<void *>(mock_GetSpinBoxValue));
  overridePCLStub("Label/CreateLabel",
                  reinterpret_cast<void *>(mock_CreateLabel));
  overridePCLStub("Label/GetLabelText",
                  reinterpret_cast<void *>(mock_GetLabelText));
  overridePCLStub("Label/SetLabelText",
                  reinterpret_cast<void *>(mock_SetLabelText));
  overridePCLStub("Label/SetLabelAlignment",
                  reinterpret_cast<void *>(mock_SetLabelAlignment));
  overridePCLStub("Label/SetLabelWordWrappingEnabled",
                  reinterpret_cast<void *>(mock_SetLabelWordWrappingEnabled));
  overridePCLStub("Label/GetLabelWordWrappingEnabled",
                  reinterpret_cast<void *>(mock_GetLabelWordWrappingEnabled));
  overridePCLStub("Label/GetLabelMargin",
                  reinterpret_cast<void *>(mock_GetLabelMargin));
  overridePCLStub("Label/SetLabelMargin",
                  reinterpret_cast<void *>(mock_SetLabelMargin));
  overridePCLStub("Label/GetLabelRichTextEnabled",
                  reinterpret_cast<void *>(mock_GetLabelRichTextEnabled));
  overridePCLStub("Label/SetLabelRichTextEnabled",
                  reinterpret_cast<void *>(mock_SetLabelRichTextEnabled));
  overridePCLStub("Slider/CreateSlider",
                  reinterpret_cast<void *>(mock_CreateSlider));
  overridePCLStub("Slider/GetSliderValue",
                  reinterpret_cast<void *>(mock_GetSliderValue));
  overridePCLStub("Slider/SetSliderValue",
                  reinterpret_cast<void *>(mock_SetSliderValue));
  overridePCLStub("Slider/GetSliderRange",
                  reinterpret_cast<void *>(mock_GetSliderRange));
  overridePCLStub("Slider/SetSliderRange",
                  reinterpret_cast<void *>(mock_SetSliderRange));
  overridePCLStub("Slider/GetSliderStepSize",
                  reinterpret_cast<void *>(mock_GetSliderStepSize));
  overridePCLStub("Slider/SetSliderStepSize",
                  reinterpret_cast<void *>(mock_SetSliderStepSize));
  overridePCLStub("Slider/GetSliderPageSize",
                  reinterpret_cast<void *>(mock_GetSliderPageSize));
  overridePCLStub("Slider/SetSliderPageSize",
                  reinterpret_cast<void *>(mock_SetSliderPageSize));
  overridePCLStub("Slider/GetSliderTickInterval",
                  reinterpret_cast<void *>(mock_GetSliderTickInterval));
  overridePCLStub("Slider/SetSliderTickInterval",
                  reinterpret_cast<void *>(mock_SetSliderTickInterval));
  overridePCLStub("Slider/GetSliderTickStyle",
                  reinterpret_cast<void *>(mock_GetSliderTickStyle));
  overridePCLStub("Slider/SetSliderTickStyle",
                  reinterpret_cast<void *>(mock_SetSliderTickStyle));
  overridePCLStub("Slider/GetSliderTrackingEnabled",
                  reinterpret_cast<void *>(mock_GetSliderTrackingEnabled));
  overridePCLStub("Slider/SetSliderTrackingEnabled",
                  reinterpret_cast<void *>(mock_SetSliderTrackingEnabled));
  overridePCLStub(
      "Slider/SetSliderValueUpdatedEventRoutine",
      reinterpret_cast<void *>(mock_SetSliderValueUpdatedEventRoutine));
  overridePCLStub("Slider/SetSliderRangeUpdatedEventRoutine",
                  reinterpret_cast<void *>(mock_SetEventRoutine));
  overridePCLStub("Edit/CreateEdit", reinterpret_cast<void *>(mock_CreateEdit));
  overridePCLStub("Edit/GetEditText",
                  reinterpret_cast<void *>(mock_GetEditText));
  overridePCLStub("Edit/SetEditText",
                  reinterpret_cast<void *>(mock_SetEditText));
  overridePCLStub("Edit/GetEditReadOnly",
                  reinterpret_cast<void *>(mock_GetEditReadOnly));
  overridePCLStub("Edit/SetEditReadOnly",
                  reinterpret_cast<void *>(mock_SetEditReadOnly));
  overridePCLStub("Edit/SetCaretPositionUpdatedEventRoutine",
                  reinterpret_cast<void *>(mock_SetEventRoutine));
  overridePCLStub("Edit/SetEditCompletedEventRoutine",
                  reinterpret_cast<void *>(mock_SetEditCompletedEventRoutine));
  overridePCLStub("Edit/SetReturnPressedEventRoutine",
                  reinterpret_cast<void *>(mock_SetEventRoutine));
  overridePCLStub("Edit/SetSelectionUpdatedEventRoutine",
                  reinterpret_cast<void *>(mock_SetEventRoutine));
  overridePCLStub("Edit/SetTextUpdatedEventRoutine",
                  reinterpret_cast<void *>(mock_SetTextUpdatedEventRoutine));
  overridePCLStub("Edit/SetEditValidatingRegExp",
                  reinterpret_cast<void *>(mock_SetEditValidatingRegExp));
  overridePCLStub("Dialog/SetExecuteDialogEventRoutine",
                  reinterpret_cast<void *>(mock_SetEventRoutine));
  overridePCLStub("Dialog/SetReturnDialogEventRoutine",
                  reinterpret_cast<void *>(mock_SetEventRoutine));
  overridePCLStub("UI/AttachToUIObject",
                  reinterpret_cast<void *>(mock_AttachToUIObject));
  overridePCLStub("UI/DetachFromUIObject",
                  reinterpret_cast<void *>(mock_DetachFromUIObject));
  overridePCLStub("UI/GetUIObjectRefCount",
                  reinterpret_cast<void *>(mock_GetUIObjectRefCount));
  overridePCLStub("Control/GetControlResourcePixelRatio",
                  reinterpret_cast<void *>(mock_GetControlResourcePixelRatio));
  overridePCLStub("ViewList/CreateViewList",
                  reinterpret_cast<void *>(mock_CreateViewList));
  overridePCLStub("ViewList/RegenerateViewList",
                  reinterpret_cast<void *>(mock_RegenerateViewList));
  overridePCLStub("ViewList/GetViewListContents",
                  reinterpret_cast<void *>(mock_GetViewListContents));
  overridePCLStub("ViewList/SetViewListViewSelectedEventRoutine",
                  reinterpret_cast<void *>(mock_SetEventRoutine));
  overridePCLStub("ViewList/SetViewListCurrentViewUpdatedEventRoutine",
                  reinterpret_cast<void *>(mock_SetEventRoutine));
  overridePCLStub("Dialog/ExecuteDialog",
                  reinterpret_cast<void *>(mock_ExecuteDialog));
  overridePCLStub("Dialog/ReturnDialog",
                  reinterpret_cast<void *>(mock_ReturnDialog));
  overridePCLStub("Edit/GetEditValid",
                  reinterpret_cast<void *>(mock_GetEditValid));
  overridePCLStub("Button/SetButtonDefaultEnabled",
                  reinterpret_cast<void *>(mock_SetButtonDefaultEnabled));
  overridePCLStub("Dialog/ExecuteOpenFileDialog",
                  reinterpret_cast<void *>(mock_ExecuteOpenFileDialog));
  overridePCLStub(
      "Dialog/ExecuteOpenMultipleFilesDialog",
      reinterpret_cast<void *>(mock_ExecuteOpenMultipleFilesDialog));
  overridePCLStub("Dialog/ExecuteSaveFileDialog",
                  reinterpret_cast<void *>(mock_ExecuteSaveFileDialog));
  overridePCLStub("Dialog/ExecuteGetDirectoryDialog",
                  reinterpret_cast<void *>(mock_ExecuteGetDirectoryDialog));
}

} // namespace blastro
