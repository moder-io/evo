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
MIN_SAMPLE_INTERVAL = {"desktop": 0.5, "server": 1.0}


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


def server_metric(payload, metric):
    return next((item.get("value") for item in payload["metrics"]
                 if isinstance(item, dict) and item.get("id") == metric), None)


def metric_percent(component, payload, metric):
    if component == "server":
        value = server_metric(payload, metric)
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
    parser.add_argument("--max-temperature", type=bounded_number(-20, 150),
                        help="temperatura máxima de CPU en °C (Server)")
    parser.add_argument("--min-uptime", type=bounded_number(0, 10**10),
                        help="mínimo de segundos desde el arranque")
    parser.add_argument("--max-duration-ms", type=bounded_number(1, 120000),
                        help="falla si el diagnóstico completo supera esta duración en ms")
    parser.add_argument("--require-service", action="append", default=[], metavar="ID",
                        help="exige que el servicio de Server esté online (repetible)")
    parser.add_argument("--fail-on-critical", action="store_true",
                        help="falla si Server tiene alertas críticas activas")
    parser.add_argument("--fail-fast", action="store_true",
                        help="termina la serie en el primer error o límite incumplido")
    parser.add_argument("--count", type=int, default=1, help="número de comprobaciones (1–1000)")
    parser.add_argument("--interval", type=bounded_number(0.1, 3600), default=5,
                        help="pausa en segundos entre comprobaciones (mínimo 0.5 en Desktop y 1 en Server)")
    args = parser.parse_args()
    if args.fail_on_critical and args.component != "server":
        parser.error("--fail-on-critical requiere el componente server")
    if args.max_temperature is not None and args.component != "server":
        parser.error("--max-temperature requiere el componente server")
    if args.require_service and args.component != "server":
        parser.error("--require-service requiere el componente server")
    minimum_interval = MIN_SAMPLE_INTERVAL[args.component]
    if args.count > 1 and args.interval < minimum_interval:
        parser.error(f"--interval debe ser al menos {minimum_interval:g} s para {args.component}")
    if not 1 <= args.count <= 1000:
        parser.error("--count debe estar entre 1 y 1000")

    try:
        token = args.token_file.read_text(encoding="utf-8").strip()
    except (OSError, UnicodeError):
        parser.exit(1, "EVO: no se pudo leer el archivo de token\n")

    exit_code = 0
    for sample in range(args.count):
        if sample:
            time.sleep(args.interval)
        code, result, error = probe(args, token)
        if result is not None:
            print(json.dumps(result) if isinstance(result, dict) else result, flush=True)
        if error:
            print(f"EVO: {error}", file=sys.stderr)
        if code and args.fail_fast:
            return code
        if code == 1 or exit_code == 1:
            exit_code = 1
        else:
            exit_code = max(exit_code, code)
    return exit_code


def probe(args, token):
    try:
        started = time.monotonic()
        payload = check_status(args.component, args.url, token, timeout=args.timeout)
        duration_ms = round((time.monotonic() - started) * 1000)
        metrics = {}
        failures = []
        if args.max_duration_ms is not None and duration_ms > args.max_duration_ms:
            failures.append(f"duración {duration_ms} ms supera {args.max_duration_ms:g} ms")
        system = payload.get("system") if args.component == "server" else payload["telemetry"]
        uptime = system.get("uptime_seconds") if isinstance(system, dict) else None
        if type(uptime) is not int or uptime < 0:
            uptime = None
        if args.min_uptime is not None:
            if uptime is None:
                failures.append("tiempo de actividad no disponible")
            elif uptime < args.min_uptime:
                failures.append(f"actividad de {uptime} s inferior a {args.min_uptime:g} s")
        extra = {}
        if args.component == "server":
            temperature = server_metric(payload, "temperature")
            if type(temperature) not in (int, float) or not -20 <= temperature <= 150:
                temperature = None
            extra["temperature_c"] = temperature
            if args.max_temperature is not None:
                if temperature is None:
                    failures.append("temperatura no disponible")
                elif temperature > args.max_temperature:
                    failures.append(f"temperatura {temperature} °C supera {args.max_temperature:g} °C")
            details = system if isinstance(system, dict) else {}
            services = details.get("services")
            for name in dict.fromkeys(args.require_service):
                if not isinstance(services, dict) or services.get(name) != "online":
                    failures.append(f"servicio {name} sin confirmar en línea")
            counts = details.get("alert_summary")
            for key in ("active", "critical"):
                count = counts.get(key) if isinstance(counts, dict) else None
                extra[f"{key}_alerts"] = count if type(count) is int and count >= 0 else None
            if args.fail_on_critical:
                critical = extra["critical_alerts"]
                if critical is None:
                    failures.append("recuento de alertas críticas no disponible")
                elif critical:
                    failures.append(f"alertas críticas activas: {critical}")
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
        return 1, None, "la respuesta no contiene JSON válido"
    except (OSError, http.client.HTTPException):
        return 1, None, "no se pudo completar la conexión HTTP con el agente"
    except ValueError as error:
        return 1, None, str(error)

    if args.summary:
        result = {"component": args.component, "schema": payload["schema"],
                  "duration_ms": duration_ms, "uptime_seconds": uptime,
                  **extra, "percent": metrics, "failures": failures}
    elif args.json:
        result = payload
    else:
        result = f"EVO {args.component}: HTTP 401 sin token, HTTP 200 autenticado, esquema 1"
    return (2 if failures else 0), result, ", ".join(failures)


if __name__ == "__main__":
    sys.exit(main())
