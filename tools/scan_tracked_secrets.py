"""Scan the release candidate without printing suspected secret values."""

from __future__ import annotations

import re
import subprocess
from pathlib import Path


ROOT = Path(__file__).resolve().parents[1]
FILES = subprocess.check_output(
    ["git", "ls-files", "--cached", "--others", "--exclude-standard", "-z"],
    cwd=ROOT,
).decode("utf-8").split("\0")

SIGNATURES = (
    ("private-key", re.compile(rb"-----BEGIN (?:RSA |EC |OPENSSH |DSA )?PRIVATE KEY-----")),
    ("aws-access-key", re.compile(rb"AKIA[0-9A-Z]{16}")),
    ("github-token", re.compile(rb"gh[pousr]_[A-Za-z0-9_]{30,}")),
    ("google-api-key", re.compile(rb"AIza[0-9A-Za-z_-]{30,}")),
    ("jwt", re.compile(rb"eyJ[A-Za-z0-9_-]{10,}\.[A-Za-z0-9_-]{10,}\.[A-Za-z0-9_-]{10,}")),
    ("bearer-literal", re.compile(rb"Bearer\s+[A-Za-z0-9_-]{24,}")),
)

CREDENTIAL_LITERAL = re.compile(
    rb"(?i)(password|passwd|token|api[_-]?key|secret)\s*[:=]\s*[\"']([^\"'\r\n]{8,})[\"']"
)
SAFE_MARKERS = (
    b"example",
    b"placeholder",
    b"changeme",
    b"test-",
    b"-test",
    b"dummy",
    b"<token>",
    b"read-token",
    b"control-token",
)
SAFE_LITERAL_PATHS = (
    "android/EvoWatch/app/src/test/",
    "examples/arduino/libraries/Arduino_GFX/examples/",
    "examples/arduino/libraries/SensorLib/examples/",
)


def is_probably_safe_literal(value: bytes) -> bool:
    lowered = value.lower()
    return any(marker in lowered for marker in SAFE_MARKERS)


findings: list[tuple[str, int, str]] = []
scanned = 0
for relative in filter(None, FILES):
    path = ROOT / relative
    if not path.is_file():
        continue
    scanned += 1
    data = path.read_bytes()
    for name, pattern in SIGNATURES:
        for match in pattern.finditer(data):
            line = data.count(b"\n", 0, match.start()) + 1
            findings.append((relative, line, name))
    for match in CREDENTIAL_LITERAL.finditer(data):
        # Product tests use fixed fixtures and vendored library examples ship
        # credential placeholders. Strong signatures above are still scanned.
        if relative.startswith(SAFE_LITERAL_PATHS) or is_probably_safe_literal(match.group(2)):
            continue
        line = data.count(b"\n", 0, match.start()) + 1
        findings.append((relative, line, "credential-literal"))

if findings:
    print(f"SECRET_SCAN=REVIEW findings={len(findings)}")
    for path, line, kind in findings:
        print(f"{kind} {path}:{line}")
    raise SystemExit(1)

print(f"SECRET_SCAN=OK files={scanned}")
