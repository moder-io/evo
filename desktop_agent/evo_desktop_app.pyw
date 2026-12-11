"""EVO Desktop: Windows GUI and embedded HTTP LAN agent (no console required)."""

from __future__ import annotations

import argparse
import csv
import ctypes
import socket
import threading
import tkinter as tk
from collections import deque
from datetime import datetime, timezone
from pathlib import Path
from tkinter import filedialog, messagebox, ttk

import pystray
from PIL import Image, ImageDraw, ImageFont, ImageTk

import evo_desktop_agent as agent
from evo_desktop_runtime import (
    APP_NAME,
    APP_VERSION,
    DEFAULT_PORT,
    AgentController,
    AppPaths,
    default_settings,
    detect_lan_ip,
    generate_tokens,
    load_settings,
    read_existing_token,
    save_settings,
    set_start_with_windows,
    tokens_ready,
)


BG = "#05070A"
PANEL = "#0C1118"
PANEL_2 = "#111923"
TEXT = "#F4F7FB"
MUTED = "#8190A5"
ACCENT = "#3DE1D3"
BLUE = "#55A7FF"
WARN = "#FFB454"
ERROR = "#FF657A"
TOKEN_HIDDEN = "••••••••••••••••"
TOKEN_REVEAL_MS = 8_000
CONTROL_CAPABILITIES = (
    "allow_media", "allow_presentation", "allow_lock", "allow_reboot", "allow_shutdown"
)
_instance_mutex: tuple[object, int] | None = None


def control_permission_summary(values: dict[str, bool], paused: bool = False) -> str:
    enabled = sum(bool(values.get(key, False)) for key in CONTROL_CAPABILITIES)
    destructive = bool(values.get("allow_reboot") or values.get("allow_shutdown"))
    mode = "PAUSADO" if paused else "ACTIVO"
    system = "sistema habilitado" if destructive else "sistema protegido"
    return f"{mode}  ·  {enabled}/5 capacidades  ·  {system}"


class TelemetryHistory:
    def __init__(self, limit: int = 90) -> None:
        self._samples: deque[tuple[str, dict[str, float | None]]] = deque(maxlen=max(2, limit))

    def append(self, cpu: float | None, ram: float | None) -> None:
        def normalized(value: float | None) -> float | None:
            return None if value is None else min(100.0, max(0.0, float(value)))
        timestamp = datetime.now(timezone.utc).isoformat(timespec="milliseconds")
        self._samples.append((timestamp, {"cpu": normalized(cpu), "ram": normalized(ram)}))

    def series(self, key: str) -> list[float | None]:
        if key not in {"cpu", "ram"}:
            raise ValueError("unknown telemetry series")
        return [sample[key] for _, sample in self._samples]

    def write_csv(self, destination: Path) -> None:
        with destination.open("w", encoding="utf-8-sig", newline="") as stream:
            writer = csv.writer(stream)
            writer.writerow(("timestamp_utc", "cpu_percent", "ram_percent"))
            writer.writerows((timestamp, sample["cpu"], sample["ram"])
                             for timestamp, sample in self._samples)

    def __len__(self) -> int:
        return len(self._samples)


def acquire_single_instance() -> bool:
    global _instance_mutex
    if not hasattr(ctypes, "windll"):
        return True
    # WinDLL(use_last_error=True) is required here: without an explicit wide
    # signature ctypes may not preserve CreateMutexW's ERROR_ALREADY_EXISTS.
    kernel = ctypes.WinDLL("kernel32", use_last_error=True)
    kernel.CreateMutexW.argtypes = (ctypes.c_void_p, ctypes.c_bool, ctypes.c_wchar_p)
    kernel.CreateMutexW.restype = ctypes.c_void_p
    kernel.CloseHandle.argtypes = (ctypes.c_void_p,)
    kernel.CloseHandle.restype = ctypes.c_bool
    ctypes.set_last_error(0)
    handle = kernel.CreateMutexW(
        None, False, "Local\\EVODesktop-9E7AF0D5-EA49-4B61-92CB-D60D14C8F7E6"
    )
    if not handle:
        return False
    if ctypes.get_last_error() == 183:
        kernel.CloseHandle(handle)
        return False
    _instance_mutex = (kernel, handle)
    return True


def evo_icon(size: int = 256) -> Image.Image:
    image = Image.new("RGBA", (size, size), (5, 7, 10, 255))
    draw = ImageDraw.Draw(image)
    margin = size // 8
    draw.rounded_rectangle(
        (margin, margin, size - margin, size - margin),
        radius=size // 4,
        fill=(11, 20, 28, 255),
        outline=(61, 225, 211, 255),
        width=max(3, size // 32),
    )
    try:
        font = ImageFont.truetype("segoeuib.ttf", size // 4)
    except OSError:
        font = ImageFont.load_default()
    text = "EVO"
    bounds = draw.textbbox((0, 0), text, font=font)
    width, height = bounds[2] - bounds[0], bounds[3] - bounds[1]
    draw.text(((size - width) / 2, (size - height) / 2 - size // 32), text,
              fill=(244, 247, 251, 255), font=font)
    draw.ellipse((size * 0.44, size * 0.73, size * 0.56, size * 0.85), fill=(61, 225, 211, 255))
    return image


class EvoDesktopApp:
    def __init__(self, minimized: bool = False) -> None:
        self.paths = AppPaths.local()
        self.settings = load_settings(self.paths)
        self.root = tk.Tk()
        self.root.title(APP_NAME)
        self.root.geometry("980x680")
        self.root.minsize(880, 620)
        self.root.configure(bg=BG)
        self.root.protocol("WM_DELETE_WINDOW", self.close_window)
        self.root.report_callback_exception = self._callback_error
        self._icon_image = evo_icon(256)
        self._tk_icon = ImageTk.PhotoImage(self._icon_image)
        self.root.iconphoto(True, self._tk_icon)
        self.agent_state = tk.StringVar(value="OFFLINE")
        self.agent_detail = tk.StringVar(value="Agente detenido")
        self.telemetry = {
            "cpu": tk.StringVar(value="-- %"),
            "ram": tk.StringVar(value="-- %"),
            "disk": tk.StringVar(value="-- %"),
            "uptime": tk.StringVar(value="--"),
            "volume": tk.StringVar(value="-- %"),
        }
        self.device_states = {
            "pc": tk.StringVar(value="● ESTE EQUIPO"),
            "watch": tk.StringVar(value="○ ESPERANDO CONSULTA DEL RELOJ"),
            "mobile": tk.StringVar(value="○ CONEXIÓN BLE DIRECTA AL RELOJ"),
            "server": tk.StringVar(value="○ GESTIONADO POR EVO WATCH"),
        }
        self.watch_activity_detail = tk.StringVar(
            value="Aparecerá online cuando consulte este agente con el token de lectura"
        )
        self.device_state_labels: dict[str, ttk.Label] = {}
        self.controller = AgentController(self.paths, self._agent_state_changed)
        self.tray: pystray.Icon | None = None
        self._exiting = False
        self._telemetry_busy = False
        self.telemetry_history = TelemetryHistory()
        self._token_hide_jobs: dict[str, str] = {}
        self.pause_button_text = tk.StringVar(value="PAUSAR CONTROL")
        self._configure_style()
        self._build_ui()
        self._start_tray()
        self.root.after(250, lambda: self._initial_start(minimized))
        self.root.after(800, self._schedule_telemetry)

    def _configure_style(self) -> None:
        style = ttk.Style(self.root)
        style.theme_use("clam")
        style.configure(".", background=BG, foreground=TEXT, font=("Segoe UI", 11))
        style.configure("TFrame", background=BG)
        style.configure("Card.TFrame", background=PANEL)
        style.configure("TLabel", background=BG, foreground=TEXT)
        style.configure("Muted.TLabel", background=BG, foreground=MUTED)
        style.configure("Card.TLabel", background=PANEL, foreground=TEXT)
        style.configure("CardMuted.TLabel", background=PANEL, foreground=MUTED)
        style.configure("Title.TLabel", font=("Segoe UI Variable Display", 25, "bold"), foreground=TEXT)
        style.configure("Metric.TLabel", background=PANEL, foreground=TEXT,
                        font=("Segoe UI Variable Display", 24, "bold"))
        style.configure("Accent.TButton", background="#123A38", foreground=ACCENT,
                        borderwidth=0, padding=(18, 11), font=("Segoe UI", 10, "bold"))
        style.map("Accent.TButton", background=[("active", "#194A46")])
        style.configure("Dark.TButton", background=PANEL_2, foreground=TEXT,
                        borderwidth=0, padding=(16, 10))
        style.map("Dark.TButton", background=[("active", "#1A2633")])
        style.configure("TNotebook", background=BG, borderwidth=0)
        style.configure("TNotebook.Tab", background=BG, foreground=MUTED,
                        padding=(14, 10), borderwidth=0)
        style.map("TNotebook.Tab", foreground=[("selected", ACCENT)],
                  background=[("selected", PANEL)])
        style.configure("TCheckbutton", background=BG, foreground=TEXT)
        style.map("TCheckbutton", background=[("active", BG)])
        style.configure("TEntry", fieldbackground=PANEL_2, foreground=TEXT, insertcolor=TEXT)

    def _build_ui(self) -> None:
        outer = ttk.Frame(self.root, padding=(30, 24))
        outer.pack(fill="both", expand=True)
        header = ttk.Frame(outer)
        header.pack(fill="x", pady=(0, 18))
        ttk.Label(header, text="EVO DESKTOP", style="Title.TLabel").pack(side="left")
        ttk.Label(header, text=f"LOCAL  ·  PRIVADO  ·  EVO OS {APP_VERSION}", foreground=BLUE,
                  font=("Segoe UI", 9, "bold")).pack(side="left", padx=(18, 0), pady=(10, 0))
        status_box = ttk.Frame(header)
        status_box.pack(side="right")
        self.status_label = ttk.Label(status_box, textvariable=self.agent_state,
                                      font=("Segoe UI", 12, "bold"), foreground=MUTED)
        self.status_label.pack(anchor="e")
        ttk.Label(status_box, textvariable=self.agent_detail, style="Muted.TLabel").pack(anchor="e")

        self.book = ttk.Notebook(outer)
        self.book.pack(fill="both", expand=True)
        self.pages = {}
        for name in ("Inicio", "Dispositivos", "Control", "Aplicaciones", "Seguridad", "Ajustes"):
            frame = ttk.Frame(self.book, padding=(8, 20))
            self.book.add(frame, text=name)
            self.pages[name] = frame
        self._build_home()
        self._build_devices()
        self._build_control()
        self._build_apps()
        self._build_security()
        self._build_settings()

    def _card(self, parent: tk.Widget, title: str, column: int, row: int,
              columnspan: int = 1) -> ttk.Frame:
        card = ttk.Frame(parent, style="Card.TFrame", padding=20)
        card.grid(column=column, row=row, columnspan=columnspan, sticky="nsew", padx=7, pady=7)
        ttk.Label(card, text=title.upper(), style="CardMuted.TLabel",
                  font=("Segoe UI", 9, "bold")).pack(anchor="w")
        return card

    def _build_home(self) -> None:
        page = self.pages["Inicio"]
        for column in range(5):
            page.columnconfigure(column, weight=1)
        summary = self._card(page, "EVO Control Center", 0, 0, 5)
        self.home_online = ttk.Label(summary, text="● PC PREPARADO", style="Card.TLabel",
                                     font=("Segoe UI Variable Display", 19, "bold"))
        self.home_online.pack(anchor="w", pady=(8, 3))
        hostname = socket.gethostname()
        try:
            lan = detect_lan_ip()
        except RuntimeError:
            lan = "IP LAN no disponible"
        ttk.Label(summary, text=f"{hostname}  ·  {lan}", style="CardMuted.TLabel").pack(anchor="w")
        for index, key in enumerate(("cpu", "ram", "disk", "uptime", "volume")):
            card = self._card(page, key, index, 1)
            ttk.Label(card, textvariable=self.telemetry[key], style="Metric.TLabel").pack(anchor="w", pady=(8, 0))
        history = self._card(page, "Actividad reciente  ·  CPU / RAM", 0, 2, 5)
        legend = ttk.Frame(history, style="Card.TFrame")
        legend.pack(fill="x", pady=(7, 2))
        ttk.Label(legend, text="● CPU", foreground=ACCENT, style="Card.TLabel",
                  font=("Segoe UI", 9, "bold")).pack(side="left")
        ttk.Label(legend, text="● RAM", foreground=BLUE, style="Card.TLabel",
                  font=("Segoe UI", 9, "bold")).pack(side="left", padx=16)
        self.history_export = ttk.Button(legend, text="Exportar CSV", style="Dark.TButton",
                                         command=self.export_history, state="disabled")
        self.history_export.pack(side="right", padx=(10, 0))
        ttk.Label(legend, text="6 min · memoria local", style="CardMuted.TLabel").pack(side="right")
        self.history_canvas = tk.Canvas(
            history, height=108, bg=PANEL, highlightthickness=0, bd=0
        )
        self.history_canvas.pack(fill="x", expand=True)
        self.history_canvas.bind("<Configure>", lambda _event: self._draw_history())

        actions = self._card(page, "Acciones rápidas", 0, 3, 5)
        ttk.Button(actions, text="INICIAR", style="Accent.TButton", command=self.start_agent).pack(side="left")
        ttk.Button(actions, text="DETENER", style="Dark.TButton", command=self.stop_agent).pack(side="left", padx=10)
        ttk.Button(actions, text="REINICIAR", style="Dark.TButton", command=self.restart_agent).pack(side="left")
        ttk.Button(actions, textvariable=self.pause_button_text, style="Dark.TButton",
                   command=self.pause_control).pack(side="left", padx=10)
        ttk.Label(actions, text="HTTP LAN · sin nube · sin telemetría externa",
                  style="CardMuted.TLabel").pack(side="right")

    def export_history(self) -> None:
        destination = filedialog.asksaveasfilename(
            parent=self.root, title="Exportar actividad reciente", defaultextension=".csv",
            initialfile="evo-actividad.csv", filetypes=[("CSV", "*.csv")],
        )
        if destination:
            try:
                self.telemetry_history.write_csv(Path(destination))
            except OSError:
                messagebox.showerror("EVO Desktop", "No se pudo guardar el CSV.", parent=self.root)

    def _build_devices(self) -> None:
        page = self.pages["Dispositivos"]
        rows = (
            ("pc", "PC LOCAL", ACCENT),
            ("watch", "EVO WATCH", MUTED),
            ("mobile", "EVO MOBILE", MUTED),
            ("server", "EVO SERVER", MUTED),
        )
        for row, (key, name, color) in enumerate(rows):
            card = self._card(page, name, 0, row)
            label = ttk.Label(card, textvariable=self.device_states[key], style="Card.TLabel",
                              foreground=color, font=("Segoe UI", 12, "bold"))
            label.pack(anchor="w", pady=(8, 0))
            self.device_state_labels[key] = label
            if key == "watch":
                ttk.Label(card, textvariable=self.watch_activity_detail,
                          style="CardMuted.TLabel").pack(anchor="w", pady=(4, 0))
        page.columnconfigure(0, weight=1)

    def _build_control(self) -> None:
        page = self.pages["Control"]
        self.control_vars = {
            "allow_media": tk.BooleanVar(value=bool(self.settings["allow_media"])),
            "allow_presentation": tk.BooleanVar(value=bool(self.settings["allow_presentation"])),
            "allow_lock": tk.BooleanVar(value=bool(self.settings["allow_lock"])),
            "allow_reboot": tk.BooleanVar(value=bool(self.settings["allow_reboot"])),
            "allow_shutdown": tk.BooleanVar(value=bool(self.settings["allow_shutdown"])),
        }
        labels = (
            ("allow_media", "Multimedia y volumen", "Play/pause, anterior, siguiente, volumen y mute"),
            ("allow_presentation", "Presentaciones", "Anterior y siguiente sobre la presentación activa"),
            ("allow_lock", "Bloquear Windows", "Acción local tipada mediante Win32"),
            ("allow_reboot", "Reiniciar", "Requiere habilitación local y confirmación larga del reloj"),
            ("allow_shutdown", "Apagar", "Requiere habilitación local y confirmación larga del reloj"),
        )
        self.control_summary_var = tk.StringVar()
        summary = self._card(page, "Centro de Control", 0, 0, 2)
        self.control_summary_label = ttk.Label(
            summary, textvariable=self.control_summary_var, style="Card.TLabel",
            foreground=ACCENT, font=("Segoe UI", 12, "bold")
        )
        self.control_summary_label.pack(anchor="w", pady=(8, 2))
        ttk.Label(
            summary, text="Los cambios se aplican localmente al agente; Watch solo invoca acciones tipadas.",
            style="CardMuted.TLabel"
        ).pack(anchor="w")
        for index, (key, title, detail) in enumerate(labels):
            card = self._card(page, title, index % 2, 1 + index // 2)
            ttk.Checkbutton(card, text="PERMITIDO", variable=self.control_vars[key]).pack(side="right")
            ttk.Label(card, text=detail, style="CardMuted.TLabel").pack(anchor="w", pady=(8, 0))
            self.control_vars[key].trace_add("write", lambda *_: self._update_control_summary())
        footer = self._card(page, "Aplicar", 0, 4, 2)
        ttk.Button(footer, text="APLICAR PERMISOS", style="Accent.TButton",
                   command=self.save_and_restart).pack(side="left")
        ttk.Label(footer, text="Reinicia únicamente el agente HTTP embebido.",
                  style="CardMuted.TLabel").pack(side="left", padx=16)
        page.columnconfigure(0, weight=1)
        page.columnconfigure(1, weight=1)
        self._update_control_summary()

    def _update_control_summary(self) -> None:
        if not hasattr(self, "control_summary_var"):
            return
        values = {key: variable.get() for key, variable in self.control_vars.items()}
        paused = bool(getattr(self.controller, "control_paused", False))
        self.control_summary_var.set(control_permission_summary(values, paused))
        self.control_summary_label.configure(foreground=WARN if paused else ACCENT)

    def _build_apps(self) -> None:
        page = self.pages["Aplicaciones"]
        self.app_rows = {}
        presets = ("spotify", "powerpoint", "chrome")
        for row, app_id in enumerate(presets):
            card = self._card(page, app_id, 0, row)
            path_var = tk.StringVar(value=str(self.settings.get("apps", {}).get(app_id, {}).get("path", "")))
            enabled = tk.BooleanVar(value=bool(path_var.get()))
            ttk.Checkbutton(card, text="ON", variable=enabled).pack(side="right")
            ttk.Button(card, text="ELEGIR APLICACIÓN", style="Dark.TButton",
                       command=lambda item=app_id: self.choose_app(item)).pack(side="right", padx=12)
            ttk.Label(card, textvariable=path_var, style="CardMuted.TLabel").pack(anchor="w", pady=(8, 0))
            self.app_rows[app_id] = (enabled, path_var)
        ttk.Label(page, text="La allowlist se administra únicamente aquí. El reloj nunca envía rutas, argumentos ni comandos.",
                  style="Muted.TLabel", wraplength=760).grid(column=0, row=len(presets), sticky="w", padx=10, pady=18)
        page.columnconfigure(0, weight=1)

    def _build_security(self) -> None:
        page = self.pages["Seguridad"]
        values = (
            ("HTTP LAN", "ACTIVO cuando el agente está online"),
            ("AUTENTICACIÓN", "Tokens Bearer de lectura y control"),
        )
        for row, (name, detail) in enumerate(values):
            card = self._card(page, name, 0, row)
            ttk.Label(card, text=detail, style="Card.TLabel", wraplength=760).pack(anchor="w", pady=(8, 0))
            if row == 0:
                ttk.Button(card, text="COPIAR URL LAN", style="Dark.TButton",
                           command=self.copy_lan_url).pack(anchor="w", pady=(8, 0))

        tokens = self._card(page, "Credenciales locales", 0, len(values))
        self.security_token_values: dict[str, tk.StringVar] = {}
        token_rows = (
            ("read", "READ TOKEN", self.paths.read_token),
            ("control", "CONTROL TOKEN", self.paths.control_token),
        )
        for key, label, path in token_rows:
            row = ttk.Frame(tokens, style="Card.TFrame")
            row.pack(fill="x", pady=(10, 0))
            ttk.Label(row, text=label, style="Card.TLabel", width=18,
                      font=("Segoe UI", 10, "bold")).pack(side="left")
            value = tk.StringVar(value=TOKEN_HIDDEN)
            self.security_token_values[key] = value
            ttk.Label(row, textvariable=value, style="CardMuted.TLabel", width=30,
                      anchor="w").pack(side="left", fill="x", expand=True)
            ttk.Button(row, text="COPIAR", style="Dark.TButton",
                       command=lambda token_path=path: self.copy_security_token(token_path)).pack(side="right")
            ttk.Button(row, text="MOSTRAR", style="Dark.TButton",
                       command=lambda token_key=key, token_path=path:
                       self.show_security_token(token_key, token_path)).pack(side="right", padx=(0, 8))
        ttk.Label(tokens, text="MOSTRAR vuelve a ocultar la clave automáticamente después de 8 segundos.",
                  style="CardMuted.TLabel").pack(anchor="w", pady=(12, 0))

        remaining = (
            ("SHELL REMOTA", "NO DISPONIBLE"),
            ("CONTROL REMOTO", "Solo acciones tipadas y permitidas localmente"),
        )
        for offset, (name, detail) in enumerate(remaining, start=len(values) + 1):
            card = self._card(page, name, 0, offset)
            ttk.Label(card, text=detail, style="Card.TLabel", wraplength=760).pack(anchor="w", pady=(8, 0))
        page.columnconfigure(0, weight=1)

    def copy_lan_url(self) -> None:
        with self.controller.lock:
            server = self.controller.server
            port = server.server_port if server is not None else self.settings["port"]
        try:
            address = detect_lan_ip()
        except RuntimeError:
            messagebox.showerror(APP_NAME, "No se pudo detectar la dirección LAN.", parent=self.root)
            return
        self.root.clipboard_clear()
        self.root.clipboard_append(f"http://{address}:{port}")

    def _get_existing_token(self, path: Path) -> str | None:
        try:
            return read_existing_token(path)
        except (OSError, UnicodeError, ValueError):
            messagebox.showerror(
                APP_NAME,
                "No se pudo leer la clave existente. Comprueba que EVO Desktop esté aprovisionado.",
                parent=self.root,
            )
            return None

    def copy_security_token(self, path: Path) -> None:
        value = self._get_existing_token(path)
        if value is None:
            return
        self.root.clipboard_clear()
        self.root.clipboard_append(value)

    def show_security_token(self, key: str, path: Path) -> None:
        value = self._get_existing_token(path)
        if value is None:
            return
        previous_job = self._token_hide_jobs.pop(key, None)
        if previous_job is not None:
            self.root.after_cancel(previous_job)
        self.security_token_values[key].set(value)
        self._token_hide_jobs[key] = self.root.after(
            TOKEN_REVEAL_MS, lambda token_key=key: self.hide_security_token(token_key)
        )

    def hide_security_token(self, key: str) -> None:
        self.security_token_values[key].set(TOKEN_HIDDEN)
        self._token_hide_jobs.pop(key, None)

    def _build_settings(self) -> None:
        page = self.pages["Ajustes"]
        form = self._card(page, "Configuración local", 0, 0)
        self.name_var = tk.StringVar(value=str(self.settings["display_name"]))
        self.port_var = tk.StringVar(value=str(self.settings["port"]))
        self.start_windows_var = tk.BooleanVar(value=bool(self.settings["start_with_windows"]))
        self.minimize_tray_var = tk.BooleanVar(value=bool(self.settings["minimize_to_tray"]))
        self.minimize_start_var = tk.BooleanVar(value=bool(self.settings["minimize_on_start"]))
        self.start_agent_var = tk.BooleanVar(value=bool(self.settings["start_agent"]))
        for label, variable in (("Nombre lógico", self.name_var), ("Puerto HTTP (fijo)", self.port_var)):
            row = ttk.Frame(form, style="Card.TFrame")
            row.pack(fill="x", pady=7)
            ttk.Label(row, text=label, style="Card.TLabel", width=22).pack(side="left")
            state = "readonly" if variable is self.port_var else "normal"
            ttk.Entry(row, textvariable=variable, width=36, state=state).pack(side="left")
        for text, variable in (
            ("Iniciar EVO Desktop con Windows", self.start_windows_var),
            ("Minimizar a bandeja al cerrar", self.minimize_tray_var),
            ("Minimizar al iniciar", self.minimize_start_var),
            ("Arrancar agente automáticamente", self.start_agent_var),
        ):
            ttk.Checkbutton(form, text=text, variable=variable).pack(anchor="w", pady=5)
        ttk.Button(form, text="GUARDAR Y REINICIAR AGENTE", style="Accent.TButton",
                   command=self.save_and_restart).pack(anchor="w", pady=(18, 0))
        page.columnconfigure(0, weight=1)

    def choose_app(self, app_id: str) -> None:
        selected = filedialog.askopenfilename(
            title=f"Seleccionar {app_id}", filetypes=(("Aplicación Windows", "*.exe"),)
        )
        if selected:
            enabled, path_var = self.app_rows[app_id]
            path_var.set(selected)
            enabled.set(True)

    def _collect_settings(self) -> dict:
        settings = dict(self.settings)
        settings.update({
            "display_name": self.name_var.get().strip(),
            "port": DEFAULT_PORT,
            "start_with_windows": self.start_windows_var.get(),
            "minimize_to_tray": self.minimize_tray_var.get(),
            "minimize_on_start": self.minimize_start_var.get(),
            "start_agent": self.start_agent_var.get(),
        })
        for key, variable in self.control_vars.items():
            settings[key] = variable.get()
        settings["apps"] = {
            app_id: {"path": path_var.get()}
            for app_id, (enabled, path_var) in self.app_rows.items()
            if enabled.get() and path_var.get()
        }
        return settings

    def save_and_restart(self) -> None:
        try:
            settings = self._collect_settings()
            save_settings(self.paths, settings)
            set_start_with_windows(bool(settings["start_with_windows"]))
            self.settings = settings
            self.controller.restart()
        except Exception as error:
            messagebox.showerror(APP_NAME, str(error), parent=self.root)

    def _is_ready(self) -> bool:
        return self.paths.config.exists() and tokens_ready(self.paths)

    def _initial_start(self, minimized: bool) -> None:
        if not self._is_ready():
            self.show_onboarding()
            return
        if self.settings.get("start_agent", True):
            self.start_agent()
        if minimized or self.settings.get("minimize_on_start", False):
            self.hide()

    def show_onboarding(self) -> None:
        dialog = tk.Toplevel(self.root)
        dialog.title("Bienvenido a EVO Desktop")
        dialog.geometry("650x560")
        dialog.configure(bg=BG)
        dialog.transient(self.root)
        dialog.grab_set()
        shell = ttk.Frame(dialog, padding=32)
        shell.pack(fill="both", expand=True)
        ttk.Label(shell, text="BIENVENIDO A EVO DESKTOP", style="Title.TLabel").pack(anchor="w")
        ttk.Label(shell, text="Identidad privada local · sin cuenta · sin nube", style="Muted.TLabel").pack(anchor="w", pady=(5, 24))
        hostname = socket.gethostname()
        try:
            lan_ip = detect_lan_ip()
        except RuntimeError:
            lan_ip = ""
        name = tk.StringVar(value=str(self.settings.get("display_name") or hostname)[:32])
        ip = tk.StringVar(value=lan_ip)
        port = tk.StringVar(value=str(DEFAULT_PORT))
        for label, variable in (("Nombre lógico", name), ("IP LAN", ip), ("Puerto HTTP (fijo)", port)):
            ttk.Label(shell, text=label).pack(anchor="w", pady=(8, 3))
            state = "readonly" if variable is port else "normal"
            ttk.Entry(shell, textvariable=variable, state=state).pack(fill="x")
        progress = tk.StringVar(value="Se crearán los tokens locales de acceso.")
        ttk.Label(shell, textvariable=progress, style="Muted.TLabel", wraplength=560).pack(anchor="w", pady=18)
        activate = ttk.Button(shell, text="ACTIVAR EVO DESKTOP", style="Accent.TButton")
        activate.pack(anchor="w")

        def complete() -> None:
            try:
                settings = default_settings()
                settings.update(self.settings)
                settings["display_name"] = name.get().strip()
                settings["port"] = DEFAULT_PORT
                save_settings(self.paths, settings)
                read_token, control_token = generate_tokens(self.paths)
                self.settings = load_settings(self.paths)
                self.root.after(0, lambda: ready(read_token, control_token, ip.get().strip(), DEFAULT_PORT))
            except Exception as error:
                self.root.after(0, lambda: failed(str(error)))

        def begin() -> None:
            activate.state(["disabled"])
            progress.set("Creando configuración HTTP y tokens…")
            threading.Thread(target=complete, name="evo-onboarding", daemon=True).start()

        def failed(message: str) -> None:
            activate.state(["!disabled"])
            progress.set(message)

        def ready(read_token: str, control_token: str, ip_value: str, port_value: int) -> None:
            for child in shell.winfo_children():
                child.destroy()
            ttk.Label(shell, text="LISTO PARA CONECTAR EVO WATCH", style="Title.TLabel").pack(anchor="w")
            ttk.Label(shell, text=f"http://{ip_value}:{port_value}", foreground=ACCENT,
                      font=("Segoe UI", 14, "bold")).pack(anchor="w", pady=(14, 24))
            ttk.Label(shell, text="Los tokens solo se ofrecen para copiar durante este aprovisionamiento. Después quedan ocultos.",
                      style="Muted.TLabel", wraplength=560).pack(anchor="w", pady=(0, 14))

            def copy_secret(value: str) -> None:
                dialog.clipboard_clear()
                dialog.clipboard_append(value)

            ttk.Button(shell, text="COPIAR TOKEN DE LECTURA", style="Dark.TButton",
                       command=lambda: copy_secret(read_token)).pack(anchor="w", pady=5)
            ttk.Button(shell, text="COPIAR TOKEN DE CONTROL", style="Dark.TButton",
                       command=lambda: copy_secret(control_token)).pack(anchor="w", pady=5)

            def finish() -> None:
                dialog.clipboard_clear()
                dialog.grab_release()
                dialog.destroy()
                self.start_agent()

            ttk.Button(shell, text="FINALIZAR", style="Accent.TButton", command=finish).pack(anchor="w", pady=(26, 0))

        activate.configure(command=begin)

    def _agent_state_changed(self, state: str, detail: str) -> None:
        if self._exiting:
            return
        self.root.after(0, lambda: self._apply_agent_state(state, detail))

    def _apply_agent_state(self, state: str, detail: str) -> None:
        self.agent_state.set(f"● AGENTE {state}")
        self.agent_detail.set(detail)
        color = ACCENT if state == "ONLINE" else WARN if state == "STARTING" else ERROR if state == "ERROR" else MUTED
        self.status_label.configure(foreground=color)
        self.home_online.configure(text=f"● PC {state}", foreground=color)
        self.device_states["pc"].set(f"● AGENTE {state}")
        self.device_state_labels["pc"].configure(foreground=color)
        if self.tray:
            self.tray.title = f"EVO Desktop · {state}"

    def _background(self, operation) -> None:
        def run() -> None:
            try:
                operation()
            except Exception as error:
                self.root.after(0, lambda: messagebox.showerror(APP_NAME, str(error), parent=self.root))
        threading.Thread(target=run, name="evo-agent-control", daemon=True).start()

    def start_agent(self) -> None:
        self._background(self.controller.start)

    def stop_agent(self) -> None:
        self._background(self.controller.stop)

    def restart_agent(self) -> None:
        self._background(self.controller.restart)

    def pause_control(self) -> None:
        paused = not self.controller.control_paused
        self.controller.set_control_paused(paused)
        self.agent_detail.set("Control remoto pausado" if paused else "Control remoto activo")
        self.pause_button_text.set("REANUDAR CONTROL" if paused else "PAUSAR CONTROL")
        self._update_control_summary()

    def _schedule_telemetry(self) -> None:
        if not self._telemetry_busy:
            self._telemetry_busy = True
            threading.Thread(target=self._read_telemetry, name="evo-telemetry", daemon=True).start()
        if not self._exiting:
            self.root.after(4000, self._schedule_telemetry)

    def _read_telemetry(self) -> None:
        try:
            cpu = agent.cpu_percent(0.1)
            ram = agent.memory_percent()
            disk = agent.system_drive_usage()
            uptime = agent.uptime_seconds()
            volume = agent.volume_percent()
            values = {
                "cpu": "-- %" if cpu is None else f"{cpu:.0f} %",
                "ram": "-- %" if ram is None else f"{ram:.0f} %",
                "disk": "-- %" if not disk else f"{disk['percent']:.0f} %",
                "uptime": "--" if uptime is None else f"{uptime // 86400}d {(uptime % 86400) // 3600}h",
                "volume": "-- %" if volume is None else f"{volume} %",
            }
            sample = {"cpu": cpu, "ram": ram}
            activity = self.controller.client_activity()
            self.root.after(0, lambda: self._apply_live_values(values, activity, sample))
        finally:
            self._telemetry_busy = False

    def _apply_live_values(self, values: dict[str, str],
                           activity: tuple[float, str] | None,
                           sample: dict[str, float | None] | None = None) -> None:
        for key, value in values.items():
            self.telemetry[key].set(value)
        if sample is not None:
            self.telemetry_history.append(sample.get("cpu"), sample.get("ram"))
            self.history_export.state(["!disabled"])
            self._draw_history()
        if activity is None:
            self.device_states["watch"].set("○ SIN ACTIVIDAD HTTP DEL RELOJ")
            self.watch_activity_detail.set(
                "Comprueba en el reloj: http://IP-DE-ESTE-PC:9443 y el READ TOKEN actual"
            )
            self.device_state_labels["watch"].configure(foreground=MUTED)
            return
        age, address = activity
        if age <= 420:
            self.device_states["watch"].set("● RELOJ CONECTADO AL AGENTE")
            self.device_state_labels["watch"].configure(foreground=ACCENT)
        else:
            self.device_states["watch"].set("○ RELOJ SIN ACTIVIDAD RECIENTE")
            self.device_state_labels["watch"].configure(foreground=WARN)
        elapsed = "ahora" if age < 10 else f"hace {int(age)} s" if age < 60 else f"hace {int(age // 60)} min"
        self.watch_activity_detail.set(f"Última consulta autenticada desde {address} · {elapsed}")

    def _draw_history(self) -> None:
        if not hasattr(self, "history_canvas"):
            return
        canvas = self.history_canvas
        canvas.delete("all")
        width = max(1, canvas.winfo_width())
        height = max(1, canvas.winfo_height())
        left, top, right, bottom = 8, 8, width - 8, height - 9
        for percent in (25, 50, 75):
            y = bottom - (bottom - top) * percent / 100.0
            canvas.create_line(left, y, right, y, fill=PANEL_2, width=1)
        if len(self.telemetry_history) < 2:
            canvas.create_text(left, height / 2, text="Recopilando actividad…", fill=MUTED,
                               anchor="w", font=("Segoe UI", 9))
            return
        for key, color in (("cpu", ACCENT), ("ram", BLUE)):
            values = self.telemetry_history.series(key)
            points: list[float] = []
            for index, value in enumerate([*values, None]):
                if value is None:
                    if len(points) >= 4:
                        canvas.create_line(*points, fill=color, width=2)
                    elif points:
                        x, y = points
                        canvas.create_oval(x - 2, y - 2, x + 2, y + 2, fill=color, outline="")
                    points.clear()
                    continue
                x = left + (right - left) * index / (len(values) - 1)
                y = bottom - (bottom - top) * value / 100.0
                points.extend((x, y))

    def _start_tray(self) -> None:
        menu = pystray.Menu(
            pystray.MenuItem("Abrir EVO Desktop", lambda icon, item: self.root.after(0, self.show), default=True),
            pystray.MenuItem(lambda item: f"Estado: {self.controller.state}", None, enabled=False),
            pystray.MenuItem("Pausar control remoto", lambda icon, item: self.root.after(0, self.pause_control), checked=lambda item: self.controller.control_paused),
            pystray.MenuItem("Reiniciar agente", lambda icon, item: self.root.after(0, self.restart_agent)),
            pystray.Menu.SEPARATOR,
            pystray.MenuItem("Salir", lambda icon, item: self.root.after(0, self.exit_app)),
        )
        self.tray = pystray.Icon("evo-desktop", self._icon_image.resize((64, 64)), APP_NAME, menu)
        self.tray.run_detached()

    def show(self) -> None:
        self.root.deiconify()
        self.root.lift()
        self.root.focus_force()

    def hide(self) -> None:
        self.root.withdraw()

    def close_window(self) -> None:
        if self.minimize_tray_var.get():
            self.hide()
        else:
            self.exit_app()

    def exit_app(self) -> None:
        if self._exiting:
            return
        self._exiting = True
        self.controller.stop()
        if self.tray:
            self.tray.stop()
        self.root.destroy()

    def _callback_error(self, exc_type, value, traceback) -> None:
        messagebox.showerror(APP_NAME, str(value), parent=self.root)

    def run(self) -> None:
        self.root.mainloop()


def main() -> None:
    parser = argparse.ArgumentParser(add_help=False)
    parser.add_argument("--minimized", action="store_true")
    args, _ = parser.parse_known_args()
    if not acquire_single_instance():
        return
    try:
        EvoDesktopApp(minimized=args.minimized).run()
    finally:
        global _instance_mutex
        if _instance_mutex and hasattr(ctypes, "windll"):
            kernel, handle = _instance_mutex
            kernel.CloseHandle(handle)
            _instance_mutex = None


if __name__ == "__main__":
    main()
