"""Fast static quality gate for EVO-owned source and release invariants."""

from __future__ import annotations

import hashlib
import re
import sys
import subprocess
from pathlib import Path


ROOT = Path(__file__).resolve().parents[1]
WATCH = ROOT / "examples" / "arduino" / "Smartwatch_EVO"
ANDROID = ROOT / "android" / "EvoWatch"

PRODUCT_FILES = [
    *WATCH.glob("*.cpp"),
    *WATCH.glob("*.h"),
    *WATCH.glob("*.ino"),
    *(ANDROID / "app" / "src" / "main").rglob("*"),
    ROOT / "android" / "EvoWatch" / "app" / "build.gradle.kts",
    *(ROOT / "server").glob("*.py"),
    *(ROOT / "desktop_agent").glob("*.py"),
    *(ROOT / "desktop_agent").glob("*.pyw"),
]
PRODUCT_FILES = [
    path for path in PRODUCT_FILES
    if path.is_file() and not path.name.startswith("test_")
]

# SHA-256 of the files from the validated v1.0.0 tree.
PROTECTED_RELEASE_FILES = {
    "examples/arduino/Smartwatch_EVO/partitions.csv":
        "c6ba98f8cb818ecf0d8152ca9951378328ba4f5a28152862d9383d63986feaba",
    "examples/arduino/Smartwatch_EVO/hardware_platform.cpp":
        "dc01149bd325562951672ab6987d498c7a7565d5ccca3227dab2ac96f4313ed7",
    "examples/arduino/Smartwatch_EVO/hardware_platform.h":
        "b1620fa5f2796a133941c196cfde45770ea89b098f5b56b2826aabc820e70b10",
    "examples/arduino/Smartwatch_EVO/display_power_service.cpp":
        "8ec4d780e8b886ffdbf2a11835823c58a5ac4062719841dc7e499be24139ffa1",
    "examples/arduino/Smartwatch_EVO/display_power_service.h":
        "44aefedd41f104f8ca135cd614772660086f363e47aa2c8ec25ba833ae30d1e6",
    "examples/arduino/Smartwatch_EVO/power_service.cpp":
        "aaa23d4e7c793789e63fac5a9c178422a8d50685aa4681dde270db98f91d7090",
    "examples/arduino/Smartwatch_EVO/power_service.h":
        "1b8fc82ef4ca944876ee4142ffa862202371478a20f3147059e520d7d3d6141f",
    "examples/arduino/libraries/Mylibrary/pin_config.h":
        "d1cecfda823930ae7f688fd95bb935fd66c6b1680ee4a278251dd523acd209b9",
}


def git(*arguments: str) -> str:
    result = subprocess.run(
        ["git", *arguments], cwd=ROOT, check=True, capture_output=True, text=True
    )
    return result.stdout.strip()


def fail(message: str) -> None:
    raise SystemExit(f"QUALITY_GATE=FAIL {message}")


def check_hardware_baseline() -> None:
    for relative, expected_digest in PROTECTED_RELEASE_FILES.items():
        path = ROOT / relative
        if not path.is_file() or hashlib.sha256(path.read_bytes()).hexdigest() != expected_digest:
            fail(f"protected hardware/FQBN partition input changed: {relative}")


def read_product_text() -> dict[Path, str]:
    texts = {}
    for path in PRODUCT_FILES:
        try:
            texts[path] = path.read_text(encoding="utf-8")
        except UnicodeDecodeError:
            continue
    return texts


def check_android_policy(texts: dict[Path, str]) -> None:
    manifest = (ANDROID / "app" / "src" / "main" / "AndroidManifest.xml").read_text(encoding="utf-8")
    if "android.permission.INTERNET" in manifest:
        fail("Android INTERNET permission is present")
    android_text = "\n".join(
        content for path, content in texts.items()
        if str(path).startswith(str(ANDROID))
    )
    if re.search(r"(?i)firebase|google-services|analytics", android_text):
        fail("Firebase/analytics dependency or code found in EVO Mobile")
    if "NotificationListenerService" in android_text:
        fail("NotificationListenerService was reintroduced")


def check_transport_policy(texts: dict[Path, str]) -> None:
    allowed_https_migrations = {
        WATCH / "connectivity_service.cpp": ('strncmp(pcUrl, "https://", 8)',),
    }
    for path, content in texts.items():
        for line in content.splitlines():
            allowed = allowed_https_migrations.get(path, ())
            if "https://" in line and not any(fragment in line for fragment in allowed):
                fail(f"active HTTPS URL found in {path.relative_to(ROOT)}")
        if "setInsecure(" in content:
            fail(f"setInsecure() found in {path.relative_to(ROOT)}")


def check_command_surface(texts: dict[Path, str]) -> None:
    product_text = "\n".join(texts.values())
    forbidden = {
        "shell=True": r"shell\s*=\s*True",
        "os.system": r"\bos\.system\s*\(",
        "remote shell endpoint": r"(?i)/api/[^\"']*(?:shell|cmd|powershell)",
        "erase-flash": r"(?i)(?:arduino-cli|esptool[^\n]*).*erase-flash",
        "eFuse operation": r"(?i)(?:burn_efuse|espefuse[^\n]*(?:burn|write))",
    }
    for name, pattern in forbidden.items():
        if re.search(pattern, product_text):
            fail(f"forbidden {name} in EVO-owned executable source")


def check_repository_material() -> None:
    tracked = set(filter(None, git("ls-files").splitlines()))
    ignored_tracked = git("ls-files", "--cached", "--ignored", "--exclude-standard")
    if ignored_tracked:
        fail("tracked files match ignore rules: " + ignored_tracked.replace("\n", ", "))
    private_suffixes = (".jks", ".keystore", ".p12", ".pfx", ".key")
    private_files = sorted(path for path in tracked if path.lower().endswith(private_suffixes))
    if private_files:
        fail("private key/keystore file is tracked")
    required_vendor = (
        "examples/arduino/libraries/lvgl",
        "examples/arduino/libraries/Arduino_GFX",
        "examples/arduino/libraries/Arduino_DriveBus",
        "examples/arduino/libraries/XPowersLib",
        "examples/arduino/libraries/SensorLib",
        "examples/arduino/libraries/Mylibrary",
    )
    for prefix in required_vendor:
        if not any(path.startswith(prefix + "/") for path in tracked):
            fail(f"required vendored dependency disappeared: {prefix}")
    if not any(path.startswith("examples/arduino/Smartwatch_EVO/") for path in tracked):
        fail("official EVO Watch sketch is missing")
    fqbn = "esp32:esp32:waveshare_esp32_s3_touch_amoled_206"
    readme = (ROOT / "README.md").read_text(encoding="utf-8")
    for match in re.findall(r"--fqbn\s+([^\s`]+)", readme):
        if match != fqbn:
            fail(f"unexpected FQBN documented: {match}")
    for match in re.findall(r"PartitionScheme=([^\s`]+)", readme):
        if match != "max_app_32MB":
            fail(f"unexpected partition scheme documented: {match}")


def run_child_checks() -> None:
    for script in ("check_versions.py", "scan_tracked_secrets.py"):
        result = subprocess.run(
            [sys.executable, str(ROOT / "tools" / script)], cwd=ROOT, check=False,
            capture_output=True, text=True,
        )
        if result.returncode:
            fail(f"{script} failed")
        print(result.stdout.strip())


def main() -> None:
    check_hardware_baseline()
    texts = read_product_text()
    check_android_policy(texts)
    check_transport_policy(texts)
    check_command_surface(texts)
    check_repository_material()
    run_child_checks()
    print(f"QUALITY_GATE=OK product_files={len(texts)}")


if __name__ == "__main__":
    main()
