"""Fail when an EVO OS release surface diverges from the root VERSION file."""

from __future__ import annotations

import re
from pathlib import Path


ROOT = Path(__file__).resolve().parents[1]
VERSION = (ROOT / "VERSION").read_text(encoding="utf-8").strip()


def require(path: str, pattern: str, expected: str) -> None:
    content = (ROOT / path).read_text(encoding="utf-8")
    match = re.search(pattern, content)
    if not match or match.group(1) != expected:
        actual = match.group(1) if match else "missing"
        raise SystemExit(f"{path}: expected {expected}, found {actual}")


version_match = re.fullmatch(r"(\d+)\.(\d+)\.(\d+)(?:-dev)?", VERSION)
if not version_match:
    raise SystemExit(f"VERSION is not a supported EVO semantic version: {VERSION}")
major, minor, patch = (int(value) for value in version_match.groups())
expected_android_code = major * 10_000 + minor * 100 + patch

require(
    "examples/arduino/Smartwatch_EVO/firmware_version.h",
    r'kVersion\[\]\s*=\s*"([^"]+)"',
    VERSION,
)
require(
    "desktop_agent/evo_desktop_runtime.py",
    r'APP_VERSION\s*=\s*"([^"]+)"',
    VERSION,
)
require(
    "desktop_agent/EVO-Desktop-Setup.iss",
    r'MyAppVersion\s+"([^"]+)"',
    VERSION,
)
require(
    "desktop_agent/evo_desktop_version_info.txt",
    r"ProductVersion', '([^']+)'",
    VERSION,
)
require(
    "desktop_agent/evo_desktop_version_info.txt",
    r"FileVersion', '([^']+)'",
    VERSION,
)
numeric_version = f"{major}, {minor}, {patch}, 0"
require(
    "desktop_agent/evo_desktop_version_info.txt",
    r"filevers=\(([^)]+)\)",
    numeric_version,
)

gradle = (ROOT / "android/EvoWatch/app/build.gradle.kts").read_text(encoding="utf-8")
if 'resolve("../../VERSION")' not in gradle or "versionName = evoVersion" not in gradle:
    raise SystemExit("Android versionName is not sourced from the root VERSION file")
if "versionCode = evoVersionCode" not in gradle:
    raise SystemExit("Android versionCode is not derived from the root VERSION file")
if "evoMajor.toInt() * 10_000 + evoMinor.toInt() * 100 + evoPatch.toInt()" not in gradle:
    raise SystemExit("Android versionCode formula has changed")

documented_version = f"{major}.{minor}-dev" if VERSION.endswith("-dev") else VERSION
readme = (ROOT / "README.md").read_text(encoding="utf-8")
if documented_version not in readme:
    raise SystemExit(f"README.md: product version {documented_version} is missing")

print(f"EVO OS version surfaces: {VERSION}; Android versionCode={expected_android_code}")
