"""theme.py - the app's look: colour tokens, typography and the Qt stylesheet.

One token table per theme; the stylesheet is generated from it, so every widget
reads from the same palette and switching theme is a single call. Widgets that
paint themselves (status pills, usage bars, charts) ask current() for colours
instead of hard-coding them.
"""
from __future__ import annotations

from dataclasses import dataclass

from PySide6.QtGui import QColor, QFont, QPalette
from PySide6.QtWidgets import QApplication

FONT_UI = "Segoe UI"
FONT_MONO = "Cascadia Mono"
FONT_MONO_FALLBACK = "Consolas"


@dataclass(frozen=True)
class Theme:
    name: str
    background: str
    surface: str
    surface_alt: str
    sidebar: str
    border: str
    text: str
    text_muted: str
    accent: str
    accent_hover: str
    accent_text: str
    success: str
    warning: str
    danger: str
    info: str
    selection: str
    log_background: str

    def qcolor(self, token: str) -> QColor:
        return QColor(getattr(self, token))


DARK = Theme(
    name="dark",
    background="#0e1116",
    surface="#161b22",
    surface_alt="#1c232d",
    sidebar="#0b0e13",
    border="#2a3240",
    text="#e6eaf0",
    text_muted="#8b95a5",
    accent="#4c8dff",
    accent_hover="#6aa1ff",
    accent_text="#ffffff",
    success="#35c47c",
    warning="#f0b54a",
    danger="#f0616d",
    info="#5ab8f0",
    selection="#24406e",
    log_background="#0a0d12",
)

LIGHT = Theme(
    name="light",
    background="#f3f5f8",
    surface="#ffffff",
    surface_alt="#f7f8fa",
    sidebar="#eaeef3",
    border="#d8dee7",
    text="#1a1f27",
    text_muted="#5d6878",
    accent="#2f6fec",
    accent_hover="#1f5bd6",
    accent_text="#ffffff",
    success="#1f9d5c",
    warning="#c98a12",
    danger="#d63c49",
    info="#1f8fc8",
    selection="#cfe0ff",
    log_background="#fbfcfd",
)

THEMES = {"dark": DARK, "light": LIGHT}

_current: Theme = DARK
_listeners: list = []


def current() -> Theme:
    return _current


def on_change(callback) -> None:
    """Call callback(theme) whenever the theme is switched."""
    _listeners.append(callback)


def mono_font(point_size: int = 9) -> QFont:
    font = QFont(FONT_MONO, point_size)
    if not QFont(FONT_MONO).exactMatch():
        font = QFont(FONT_MONO_FALLBACK, point_size)
    font.setStyleHint(QFont.Monospace)
    return font


def apply(app: QApplication, name: str) -> Theme:
    global _current
    _current = THEMES.get(name, DARK)
    t = _current

    app.setStyle("Fusion")
    font = QFont(FONT_UI, 10)
    app.setFont(font)

    palette = QPalette()
    palette.setColor(QPalette.Window, t.qcolor("background"))
    palette.setColor(QPalette.WindowText, t.qcolor("text"))
    palette.setColor(QPalette.Base, t.qcolor("surface"))
    palette.setColor(QPalette.AlternateBase, t.qcolor("surface_alt"))
    palette.setColor(QPalette.Text, t.qcolor("text"))
    palette.setColor(QPalette.Button, t.qcolor("surface_alt"))
    palette.setColor(QPalette.ButtonText, t.qcolor("text"))
    palette.setColor(QPalette.Highlight, t.qcolor("accent"))
    palette.setColor(QPalette.HighlightedText, t.qcolor("accent_text"))
    palette.setColor(QPalette.ToolTipBase, t.qcolor("surface_alt"))
    palette.setColor(QPalette.ToolTipText, t.qcolor("text"))
    palette.setColor(QPalette.PlaceholderText, t.qcolor("text_muted"))
    palette.setColor(QPalette.Disabled, QPalette.Text, t.qcolor("text_muted"))
    palette.setColor(QPalette.Disabled, QPalette.ButtonText, t.qcolor("text_muted"))
    app.setPalette(palette)
    app.setStyleSheet(stylesheet(t))

    for callback in list(_listeners):
        callback(t)
    return t


def stylesheet(t: Theme) -> str:
    return f"""
* {{ outline: none; }}
QWidget {{ color: {t.text}; }}
QMainWindow, #PageRoot {{ background: {t.background}; }}
QToolTip {{ background: {t.surface_alt}; color: {t.text}; border: 1px solid {t.border};
            padding: 6px 8px; border-radius: 6px; }}

/* ---- sidebar ---- */
#Sidebar {{ background: {t.sidebar}; border-right: 1px solid {t.border}; }}
#AppTitle {{ font-size: 16pt; font-weight: 600; }}
#AppSubtitle {{ color: {t.text_muted}; font-size: 9pt; }}
#NavButton {{ text-align: left; padding: 9px 14px; border: none; border-radius: 8px;
              color: {t.text_muted}; font-size: 10pt; background: transparent; }}
#NavButton:hover {{ background: {t.surface_alt}; color: {t.text}; }}
#NavButton:checked {{ background: {t.surface}; color: {t.text}; font-weight: 600;
                      border-left: 3px solid {t.accent}; }}
#NavSection {{ color: {t.text_muted}; font-size: 8pt; font-weight: 600;
               letter-spacing: 1px; padding: 12px 14px 4px 14px; }}

/* ---- page chrome ---- */
#PageTitle {{ font-size: 20pt; font-weight: 600; }}
#PageSubtitle {{ color: {t.text_muted}; font-size: 10pt; }}
#SectionTitle {{ font-size: 11pt; font-weight: 600; }}
#Muted {{ color: {t.text_muted}; }}
#Hint {{ color: {t.text_muted}; font-size: 9pt; }}

#Card {{ background: {t.surface}; border: 1px solid {t.border}; border-radius: 12px; }}
#Card[selected="true"] {{ border: 2px solid {t.accent}; }}
#Card[interactive="true"]:hover {{ border: 1px solid {t.accent}; }}
#CardTitle {{ font-size: 11pt; font-weight: 600; }}
#Banner {{ border-radius: 10px; padding: 12px 16px; font-weight: 600; }}
#Banner[tone="success"] {{ background: {_mix(t.success, t.surface)}; color: {t.success};
                           border: 1px solid {t.success}; }}
#Banner[tone="danger"] {{ background: {_mix(t.danger, t.surface)}; color: {t.danger};
                          border: 1px solid {t.danger}; }}
#Banner[tone="warning"] {{ background: {_mix(t.warning, t.surface)}; color: {t.warning};
                           border: 1px solid {t.warning}; }}
#Banner[tone="info"] {{ background: {_mix(t.info, t.surface)}; color: {t.info};
                        border: 1px solid {t.info}; }}

/* ---- buttons ---- */
QPushButton {{ background: {t.surface_alt}; border: 1px solid {t.border}; border-radius: 8px;
               padding: 7px 14px; }}
QPushButton:hover {{ border-color: {t.accent}; }}
QPushButton:pressed {{ background: {t.border}; }}
QPushButton:disabled {{ color: {t.text_muted}; background: {t.surface}; border-color: {t.border}; }}
QPushButton[kind="primary"] {{ background: {t.accent}; color: {t.accent_text}; border: none;
                               font-weight: 600; }}
QPushButton[kind="primary"]:hover {{ background: {t.accent_hover}; }}
QPushButton[kind="primary"]:disabled {{ background: {t.border}; color: {t.text_muted}; }}
QPushButton[kind="danger"] {{ background: transparent; color: {t.danger}; border: 1px solid {t.danger}; }}
QPushButton[kind="danger"]:hover {{ background: {_mix(t.danger, t.surface)}; }}
QPushButton[kind="ghost"] {{ background: transparent; border: none; color: {t.text_muted}; padding: 6px 8px; }}
QPushButton[kind="ghost"]:hover {{ color: {t.text}; background: {t.surface_alt}; }}
QToolButton {{ background: transparent; border: none; border-radius: 6px; padding: 4px; }}
QToolButton:hover {{ background: {t.surface_alt}; }}

/* ---- inputs ---- */
QLineEdit, QSpinBox, QDoubleSpinBox, QComboBox, QPlainTextEdit, QTextEdit {{
    background: {t.surface_alt}; border: 1px solid {t.border}; border-radius: 8px;
    padding: 6px 8px; selection-background-color: {t.selection}; }}
QLineEdit:focus, QSpinBox:focus, QComboBox:focus {{ border-color: {t.accent}; }}
QComboBox::drop-down {{ border: none; width: 22px; }}
QComboBox QAbstractItemView {{ background: {t.surface}; border: 1px solid {t.border};
                               selection-background-color: {t.selection}; padding: 4px; }}
QSpinBox::up-button, QSpinBox::down-button {{ width: 16px; border: none; }}
QCheckBox, QRadioButton {{ spacing: 8px; }}
QCheckBox::indicator, QRadioButton::indicator {{ width: 16px; height: 16px; }}
QCheckBox::indicator {{ border: 1px solid {t.border}; border-radius: 4px; background: {t.surface_alt}; }}
QCheckBox::indicator:checked {{ background: {t.accent}; border-color: {t.accent}; }}
QCheckBox::indicator:indeterminate {{ background: {t.warning}; border-color: {t.warning}; }}
QRadioButton::indicator {{ border: 1px solid {t.border}; border-radius: 8px; background: {t.surface_alt}; }}
QRadioButton::indicator:checked {{ background: {t.accent}; border: 4px solid {t.surface_alt}; }}

/* ---- segmented control ---- */
#Segment QPushButton {{ border-radius: 0; margin: 0; padding: 6px 14px; }}
#Segment QPushButton:checked {{ background: {t.accent}; color: {t.accent_text}; border-color: {t.accent}; }}
#Segment QPushButton[position="first"] {{ border-top-left-radius: 8px; border-bottom-left-radius: 8px; }}
#Segment QPushButton[position="last"] {{ border-top-right-radius: 8px; border-bottom-right-radius: 8px; }}

/* ---- tables, trees, lists ---- */
QTableView, QTreeView, QListView, QTableWidget, QTreeWidget, QListWidget {{
    background: {t.surface}; border: 1px solid {t.border}; border-radius: 10px;
    gridline-color: {t.border}; selection-background-color: {t.selection};
    selection-color: {t.text}; alternate-background-color: {t.surface_alt}; }}
QHeaderView::section {{ background: {t.surface_alt}; color: {t.text_muted}; border: none;
                        border-bottom: 1px solid {t.border}; padding: 6px 8px; font-weight: 600; }}
QTableView::item, QTreeView::item, QListView::item {{ padding: 4px 6px; }}
QListWidget#RunList::item {{ border-bottom: 1px solid {t.border}; padding: 8px; }}
QListWidget#RunList::item:selected {{ background: {t.selection}; }}

/* ---- tabs ---- */
QTabWidget::pane {{ border: 1px solid {t.border}; border-radius: 10px; top: -1px; background: {t.surface}; }}
QTabBar::tab {{ background: transparent; color: {t.text_muted}; padding: 8px 14px; border: none;
                border-bottom: 2px solid transparent; }}
QTabBar::tab:selected {{ color: {t.text}; border-bottom: 2px solid {t.accent}; font-weight: 600; }}
QTabBar::tab:hover {{ color: {t.text}; }}

/* ---- progress ---- */
QProgressBar {{ background: {t.surface_alt}; border: 1px solid {t.border}; border-radius: 6px;
                text-align: center; height: 14px; color: {t.text}; font-size: 8pt; }}
QProgressBar::chunk {{ background: {t.accent}; border-radius: 5px; }}

/* ---- scrollbars ---- */
QScrollBar:vertical {{ background: transparent; width: 10px; margin: 2px; }}
QScrollBar::handle:vertical {{ background: {t.border}; border-radius: 4px; min-height: 30px; }}
QScrollBar::handle:vertical:hover {{ background: {t.text_muted}; }}
QScrollBar:horizontal {{ background: transparent; height: 10px; margin: 2px; }}
QScrollBar::handle:horizontal {{ background: {t.border}; border-radius: 4px; min-width: 30px; }}
QScrollBar::add-line, QScrollBar::sub-line {{ width: 0; height: 0; }}
QScrollBar::add-page, QScrollBar::sub-page {{ background: transparent; }}

/* ---- log ---- */
#LogView {{ background: {t.log_background}; border: 1px solid {t.border}; border-radius: 10px;
            padding: 6px; }}

/* ---- status bar ---- */
QStatusBar {{ background: {t.sidebar}; border-top: 1px solid {t.border}; color: {t.text_muted}; }}
QStatusBar::item {{ border: none; }}
QSplitter::handle {{ background: transparent; }}
QGroupBox {{ border: 1px solid {t.border}; border-radius: 10px; margin-top: 14px; padding: 12px; }}
QGroupBox::title {{ subcontrol-origin: margin; left: 12px; padding: 0 4px; color: {t.text_muted}; }}
QMenu {{ background: {t.surface}; border: 1px solid {t.border}; padding: 4px; }}
QMenu::item {{ padding: 6px 18px; border-radius: 6px; }}
QMenu::item:selected {{ background: {t.selection}; }}
"""


def _mix(color: str, base: str, weight: float = 0.14) -> str:
    """`color` blended into `base` - a tinted background for banners."""
    c, b = QColor(color), QColor(base)
    r = round(c.red() * weight + b.red() * (1 - weight))
    g = round(c.green() * weight + b.green() * (1 - weight))
    bl = round(c.blue() * weight + b.blue() * (1 - weight))
    return QColor(r, g, bl).name()
