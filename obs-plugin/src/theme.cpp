#include "theme.h"

namespace tld {

QString darkStyleSheet() {
    // fromLatin1 rather than QStringLiteral: MSVC's preprocessor mis-handles
    // the UTF-16 literal prefix combined with a raw string literal.
    return QString::fromLatin1(R"QSS(
QWidget {
    color: #e6e9f0;
    font-family: "Segoe UI", "Inter", sans-serif;
    font-size: 9pt;
}
QWidget#TldRoot {
    background-color: #0f1117;
}
QScrollArea, QScrollArea > QWidget > QWidget {
    background: transparent;
    border: none;
}
QFrame#Panel, QWidget#Panel {
    background-color: #171b24;
    border: 1px solid #252c3b;
    border-radius: 8px;
}
QFrame#PanelFlat {
    background-color: #131722;
    border: 1px solid #222938;
    border-radius: 6px;
}
QFrame#Divider {
    background-color: #252c3b;
    max-height: 1px;
    min-height: 1px;
    border: none;
}
QLabel { background: transparent; }
QLabel#Title {
    color: #f4f6fa;
    font-size: 12pt;
    font-weight: 700;
}
QLabel#SectionTitle {
    color: #8d95a8;
    font-size: 8pt;
    font-weight: 700;
}
QLabel#Muted { color: #8d95a8; }
QLabel#Tiny { color: #778096; font-size: 8pt; }
QLabel#Value {
    color: #f4f6fa;
    font-size: 17pt;
    font-weight: 700;
}
QLabel#ValueSmall {
    color: #f4f6fa;
    font-size: 11pt;
    font-weight: 600;
}
QLabel#OkText { color: #3ddc97; }
QLabel#WarnText { color: #f5b84d; }
QLabel#ErrorText { color: #ff6b6b; }
QLabel#LinkText { color: #7cc4ff; }
QLabel#Pill {
    border-radius: 8px;
    padding: 2px 8px;
    font-size: 8pt;
    font-weight: 700;
}
QPushButton {
    background-color: #222836;
    color: #e6e9f0;
    border: 1px solid #303849;
    border-radius: 6px;
    padding: 5px 10px;
    min-height: 16px;
}
QPushButton:hover {
    background-color: #2a3244;
    border-color: #3d4860;
}
QPushButton:pressed { background-color: #1b2130; }
QPushButton:disabled {
    color: #5c6476;
    background-color: #191e29;
    border-color: #232a39;
}
QPushButton#PrimaryButton {
    background-color: #fe2c55;
    border-color: #fe2c55;
    color: #ffffff;
    font-weight: 700;
}
QPushButton#PrimaryButton:hover {
    background-color: #ff4468;
    border-color: #ff4468;
}
QPushButton#PrimaryButton:pressed { background-color: #d92045; }
QPushButton#PrimaryButton:disabled {
    background-color: #43222d;
    border-color: #43222d;
    color: #8f7580;
}
QPushButton#DangerButton {
    background-color: transparent;
    border-color: #5a2a33;
    color: #ff8b8b;
}
QPushButton#DangerButton:hover { background-color: #3a1c23; }
QPushButton#DangerButton:disabled {
    color: #5c6476;
    background-color: #191e29;
    border-color: #232a39;
}
QPushButton#Chip {
    padding: 2px 9px;
    border-radius: 10px;
    font-size: 8pt;
    font-weight: 600;
    background-color: #141821;
    border: 1px solid #2a3142;
    color: #8d95a8;
    min-height: 14px;
}
QPushButton#Chip:checked {
    background-color: #263042;
    border-color: #3f5580;
    color: #ffffff;
}
QPushButton#LinkButton {
    background: transparent;
    border: none;
    color: #7cc4ff;
    padding: 1px 3px;
    font-size: 8pt;
}
QPushButton#LinkButton:hover { color: #a5d6ff; }
QLineEdit, QComboBox, QSpinBox, QDoubleSpinBox {
    background-color: #0f131b;
    border: 1px solid #2c3445;
    border-radius: 5px;
    padding: 4px 6px;
    color: #e6e9f0;
    selection-background-color: #fe2c55;
    min-height: 18px;
}
QLineEdit:focus, QComboBox:focus, QSpinBox:focus, QDoubleSpinBox:focus {
    border-color: #4c7dff;
}
QLineEdit:disabled, QComboBox:disabled, QSpinBox:disabled, QDoubleSpinBox:disabled {
    color: #5c6476;
    background-color: #151923;
    border-color: #212736;
}
QComboBox::drop-down { border: none; width: 18px; }
QComboBox QAbstractItemView {
    background-color: #171b24;
    color: #e6e9f0;
    border: 1px solid #2c3445;
    selection-background-color: #2a3244;
    outline: 0;
}
QCheckBox { spacing: 6px; background: transparent; }
QCheckBox::indicator, QRadioButton::indicator {
    width: 14px;
    height: 14px;
    border-radius: 3px;
    border: 1px solid #3a4356;
    background-color: #0f131b;
}
QCheckBox::indicator:checked, QRadioButton::indicator:checked {
    background-color: #fe2c55;
    border-color: #fe2c55;
}
QCheckBox:disabled, QRadioButton:disabled { color: #5c6476; }
QSlider::groove:horizontal {
    height: 4px;
    background: #2a3140;
    border-radius: 2px;
}
QSlider::sub-page:horizontal {
    background: #fe2c55;
    border-radius: 2px;
}
QSlider::handle:horizontal {
    width: 12px;
    height: 12px;
    margin: -5px 0;
    border-radius: 6px;
    background: #e6e9f0;
}
QSlider::handle:horizontal:disabled { background: #5c6476; }
QTableWidget, QListWidget {
    background-color: #0f1117;
    alternate-background-color: #121620;
    border: 1px solid #252c3b;
    border-radius: 6px;
    gridline-color: transparent;
    selection-background-color: #263042;
    selection-color: #ffffff;
    outline: 0;
}
QTableWidget::item, QListWidget::item {
    padding: 3px 5px;
    border: none;
}
QHeaderView::section {
    background-color: #171b24;
    color: #8d95a8;
    border: none;
    border-bottom: 1px solid #252c3b;
    padding: 4px 6px;
    font-size: 8pt;
    font-weight: 700;
}
QTableCornerButton::section { background-color: #171b24; border: none; }
QProgressBar {
    background-color: #1b202b;
    border: 1px solid #2a3140;
    border-radius: 4px;
    text-align: center;
    height: 14px;
    font-size: 8pt;
    color: #e6e9f0;
}
QProgressBar::chunk { background-color: #fe2c55; border-radius: 3px; }
QToolTip {
    background-color: #1d2230;
    color: #e6e9f0;
    border: 1px solid #343d52;
    padding: 4px 6px;
}
QScrollBar:vertical {
    background: transparent;
    width: 10px;
    margin: 0;
}
QScrollBar::handle:vertical {
    background: #2c3445;
    border-radius: 4px;
    min-height: 24px;
}
QScrollBar::handle:vertical:hover { background: #3b465d; }
QScrollBar::add-line:vertical, QScrollBar::sub-line:vertical { height: 0; }
QScrollBar::add-page:vertical, QScrollBar::sub-page:vertical { background: transparent; }
QScrollBar:horizontal {
    background: transparent;
    height: 10px;
    margin: 0;
}
QScrollBar::handle:horizontal {
    background: #2c3445;
    border-radius: 4px;
    min-width: 24px;
}
QScrollBar::handle:horizontal:hover { background: #3b465d; }
QScrollBar::add-line:horizontal, QScrollBar::sub-line:horizontal { width: 0; }
QScrollBar::add-page:horizontal, QScrollBar::sub-page:horizontal { background: transparent; }
)QSS");
}

} // namespace tld
