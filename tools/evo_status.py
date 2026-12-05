"""Comprueba una instalación local de EVO Desktop o Server."""

import argparse
import http.client
import json
import sys
import time
from pathlib import Path
from urllib.parse import urlsplit


ENDPOINTS = {
    "desktop": ("/api/v1/status", "pc", "telemetry", dict),
    "server": ("/api/v1/stats", "server", "metrics", list),
}
MAX_RESPONSE_BYTES = 64 * 1024


def check_status(component, url, token, *, timeout=5):
    target = urlsplit(url)
    if (
        target.scheme != "http" or not target.hostname
        or target.username is not None or target.password is not None
        or target.path not in ("", "/") or target.query or target.fragment
    ):
        raise ValueError("indica una URL base HTTP como http://192.168.1.10:8443")
    if not token or not all(33 <= ord(character) <= 126 for character in token):
        raise ValueError("el archivo debe contener un token de lectura válido")

    path, device_type, telemetry_key, telemetry_type = ENDPOINTS[component]
    connection = http.client.HTTPConnection(target.hostname, target.port, timeout=timeout)
    try:
        connection.request("GET", path)
        with connection.getresponse() as response:
            if response.status != 401:
                raise ValueError("la lectura sin credenciales debe devolver HTTP 401")
    finally:
        connection.close()

    try:
        connection.request("GET", path, headers={"Authorization": f"Bearer {token}"})
        with connection.getresponse() as response:
            if response.status != 200:
                raise ValueError(f"la lectura autenticada devolvió HTTP {response.status}")
            body = response.read(MAX_RESPONSE_BYTES + 1)
    finally:
        connection.close()

    if len(body) > MAX_RESPONSE_BYTES:
        raise ValueError("la respuesta supera el límite de 64 KiB")
    payload = json.loads(body)
    if (
        not isinstance(payload, dict) or type(payload.get("schema")) is not int
        or payload["schema"] != 1 or not isinstance(payload.get("device"), dict)
        or payload["device"].get("type") != device_type
        or not isinstance(payload.get(telemetry_key), telemetry_type)
    ):
        raise ValueError(f"la respuesta no coincide con el esquema 1 de {component}")
    return payload


def metric_percent(component, payload, metric):
    if component == "server":
        value = next((item.get("value") for item in payload["metrics"]
                      if isinstance(item, dict) and item.get("id") == metric), None)
    else:
        telemetry = payload["telemetry"]
        disk = telemetry.get("disk")
        value = disk.get("percent") if isinstance(disk, dict) else None
        if metric != "disk":
            value = telemetry.get(f"{metric}_percent")
    if type(value) not in (int, float) or not 0 <= value <= 100:
        raise ValueError(f"métrica {metric} no disponible")
    return value


def bounded_number(minimum, maximum):
    def parse(value):
        number = float(value)
        if not minimum <= number <= maximum:
            raise argparse.ArgumentTypeError(f"el valor debe estar entre {minimum} y {maximum}")
        return number
    return parse


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("component", choices=ENDPOINTS)
    parser.add_argument("url", help="URL base del agente en la LAN")
    parser.add_argument("--token-file", type=Path, required=True, help="archivo de token de lectura")
    parser.add_argument("--timeout", type=bounded_number(0.1, 60), default=5,
                        help="tiempo de espera del socket en segundos (5 por defecto)")
    output = parser.add_mutually_exclusive_group()
    output.add_argument("--json", action="store_true", help="imprime la telemetría completa en JSON")
    output.add_argument("--summary", action="store_true", help="imprime un resumen de diagnóstico en JSON")
    for metric in ("cpu", "memory", "disk"):
        parser.add_argument(f"--max-{metric}", type=bounded_number(0, 100),
                            help=f"falla si {metric} supera este porcentaje o no está disponible")
    args = parser.parse_args()

    try:
        token = args.token_file.read_text(encoding="utf-8").strip()
    except (OSError, UnicodeError):
        parser.exit(1, "EVO: no se pudo leer el archivo de token\n")

    try:
        started = time.monotonic()
        payload = check_status(args.component, args.url, token, timeout=args.timeout)
        duration_ms = round((time.monotonic() - started) * 1000)
        metrics = {}
        failures = []
        for metric in ("cpu", "memory", "disk"):
            maximum = getattr(args, f"max_{metric}")
            try:
                metrics[metric] = metric_percent(args.component, payload, metric)
            except ValueError as error:
                metrics[metric] = None
                if maximum is not None:
                    failures.append(str(error))
                continue
            if maximum is not None and metrics[metric] > maximum:
                failures.append(f"{metric} {metrics[metric]} % supera {maximum:g} %")
    except (UnicodeError, json.JSONDecodeError):
        parser.exit(1, "EVO: la respuesta no contiene JSON válido\n")
    except (OSError, http.client.HTTPException):
        parser.exit(1, "EVO: no se pudo completar la conexión HTTP con el agente\n")
    except ValueError as error:
        parser.exit(1, f"EVO: {error}\n")

    if args.summary:
        json.dump({"component": args.component, "schema": payload["schema"],
                   "duration_ms": duration_ms, "percent": metrics, "failures": failures}, sys.stdout)
        print()
    elif args.json:
        json.dump(payload, sys.stdout)
        print()
    else:
        print(f"EVO {args.component}: HTTP 401 sin token, HTTP 200 autenticado, esquema 1")
    if failures:
        parser.exit(2, "EVO: " + ", ".join(failures) + "\n")


if __name__ == "__main__":
    main()
