# Trabajo en EVO OS

La documentación de uso, compilación, despliegue, protocolo y licencias está en
[README.md](README.md). Actualízala cuando cambie el flujo que sigue quien instala o desarrolla EVO.

## Rutas y contratos

- Watch vive en `examples/arduino/Smartwatch_EVO`. El FQBN es
  `esp32:esp32:waveshare_esp32_s3_touch_amoled_206` y la partición es `max_app_32MB`.
  Revisa pines, particiones y drivers con validación física cuando un cambio de hardware los afecte.
- Separa las operaciones de red de LVGL y mantén el acceso a LVGL en el contexto principal.
- Mobile vive en `android/EvoWatch`. Usa BLE autenticado y carece de permiso Internet.
  Mantén la cola GATT serializada y comprueba emisores y consumidores al cambiar mensajes.
- Desktop vive en `desktop_agent` y Server en `server`. Server apunta a Debian con systemd
  y supervisa su propia unidad. Mantén `schema: 1` compatible, tokens de lectura y control
  separados y acciones tipadas con permisos locales.
- Conserva las licencias, cabeceras y recursos de terceros de `examples/arduino/libraries`.
  Mantén credenciales, direcciones personales, artefactos y copias locales fuera de Git.

## Validación

Ejecuta desde la raíz los controles que correspondan al cambio:

```sh
python tools/check_quality_gates.py
python tools/test_watch_protocol_contract.py
python -m unittest discover -s server -p 'test_*.py'
```

Ejecuta la suite de Desktop en Windows y usa los comandos de Android y Watch del README.
Si cambia la integración BLE, comprueba el estado completo en un teléfono y reloj reales.
Las comprobaciones automatizadas de energía deben simular el apagado y el reinicio.
Mantén las superficies de versión alineadas con `VERSION`.
