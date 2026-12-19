"""Sleek Ctrl+K searchable Command Palette overlay for EDA STUDIO."""
from __future__ import annotations

from dataclasses import dataclass
from typing import Callable

from PySide6.QtCore import Qt, Signal
from PySide6.QtGui import QKeyEvent
from PySide6.QtWidgets import (
    QDialog,
    QHBoxLayout,
    QLabel,
    QLineEdit,
    QListWidget,
    QListWidgetItem,
    QVBoxLayout,
)

from .theme import ThemePalette, get_palette


@dataclass
class PaletteCommand:
    cmd_id: str
    title: str
    category: str
    shortcut: str = ""
    callback: Callable[[], None] | None = None
    badge: str = ""


class CommandPalette(QDialog):
    """Frameless centered quick-action palette triggered by Ctrl+K."""

    command_triggered = Signal(str)

    def __init__(self, parent=None, palette: ThemePalette | None = None) -> None:
        super().__init__(parent)
        self._palette = palette or get_palette("obsidian")
        self._commands: list[PaletteCommand] = []
        self.setWindowFlags(Qt.WindowType.Popup | Qt.WindowType.FramelessWindowHint)
        self.setAttribute(Qt.WidgetAttribute.WA_TranslucentBackground, False)
        self.setFixedSize(560, 380)

        lay = QVBoxLayout(self)
        lay.setContentsMargins(10, 10, 10, 10)
        lay.setSpacing(6)

        hdr = QHBoxLayout()
        icon_lbl = QLabel("⌘")
        icon_lbl.setStyleSheet(f"color: {self._palette.accent}; font-size: 15px; font-weight: 700; padding: 0 4px;")
        self._search = QLineEdit()
        self._search.setPlaceholderText("Type a command, view, stage, or shortcut...")
        self._search.setClearButtonEnabled(True)
        self._search.textChanged.connect(self._filter)
        self._search.installEventFilter(self)
        hdr.addWidget(icon_lbl)
        hdr.addWidget(self._search, 1)
        lay.addLayout(hdr)

        self._list = QListWidget()
        self._list.setUniformItemSizes(True)
        self._list.itemActivated.connect(self._activate_item)
        self._list.itemClicked.connect(self._activate_item)
        lay.addWidget(self._list, 1)

        hint = QLabel("↑↓ Navigate   •   Enter Run   •   Esc Close")
        hint.setAlignment(Qt.AlignmentFlag.AlignCenter)
        hint.setStyleSheet(f"color: {self._palette.text_muted}; font-size: 10.5px; font-family: 'Consolas', monospace;")
        lay.addWidget(hint)

        self.apply_theme(self._palette)

    def apply_theme(self, p: ThemePalette) -> None:
        self._palette = p
        self.setStyleSheet(
            f"CommandPalette {{ background-color: {p.bg_elevated}; border: 1px solid {p.accent}; border-radius: 8px; }}"
            f"QLineEdit {{ background: {p.bg_input}; border: 1px solid {p.border_strong}; border-radius: 5px; "
            f"padding: 7px 10px; font-size: 13px; color: {p.text_primary}; }}"
            f"QListWidget {{ background: {p.bg_panel}; border: 1px solid {p.border}; border-radius: 5px; font-size: 12px; }}"
            f"QListWidget::item {{ padding: 7px 10px; border-bottom: 1px solid {p.border}; }}"
            f"QListWidget::item:selected {{ background: {p.bg_selected}; color: {p.accent}; }}"
        )

    def set_commands(self, commands: list[PaletteCommand]) -> None:
        self._commands = list(commands)
        self._filter(self._search.text())

    def open_centered(self) -> None:
        self._search.clear()
        self._filter("")
        if self.parentWidget() is not None:
            pg = self.parentWidget().frameGeometry()
            x = pg.center().x() - self.width() // 2
            y = pg.top() + max(80, int(pg.height() * 0.16))
            self.move(x, y)
        self.show()
        self._search.setFocus()

    def _filter(self, query: str) -> None:
        q = query.strip().lower()
        terms = q.split()
        self._list.clear()
        for cmd in self._commands:
            hay = f"{cmd.category} {cmd.title} {cmd.cmd_id} {cmd.badge}".lower()
            if terms and not all(t in hay for t in terms):
                continue
            sc = f"   [{cmd.shortcut}]" if cmd.shortcut else ""
            bd = f"  <{cmd.badge}>" if cmd.badge else ""
            item = QListWidgetItem(f"{cmd.category}  ›  {cmd.title}{bd}{sc}")
            item.setData(Qt.ItemDataRole.UserRole, cmd)
            self._list.addItem(item)
        if self._list.count() > 0:
            self._list.setCurrentRow(0)

    def _activate_item(self, item: QListWidgetItem | None) -> None:
        if item is None:
            return
        cmd: PaletteCommand = item.data(Qt.ItemDataRole.UserRole)
        self.accept()
        self.command_triggered.emit(cmd.cmd_id)
        if cmd.callback is not None:
            cmd.callback()

    def eventFilter(self, obj, event) -> bool:
        if obj is self._search and isinstance(event, QKeyEvent) and event.type() == event.Type.KeyPress:
            if event.key() in (Qt.Key.Key_Down, Qt.Key.Key_Up):
                row = self._list.currentRow()
                n = self._list.count()
                if n > 0:
                    step = 1 if event.key() == Qt.Key.Key_Down else -1
                    self._list.setCurrentRow((row + step) % n)
                return True
            if event.key() in (Qt.Key.Key_Return, Qt.Key.Key_Enter):
                self._activate_item(self._list.currentItem())
                return True
            if event.key() == Qt.Key.Key_Escape:
                self.reject()
                return True
        return super().eventFilter(obj, event)
