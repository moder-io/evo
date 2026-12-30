# EVO OS

EVO OS **1.4.0** conecta un reloj ESP32-S3, un móvil Android, un PC Windows y un servidor
Debian en una red local. El reloj concentra la interacción. Mobile lo configura por Bluetooth
y presenta su estado. El reloj consulta la telemetría y envía acciones a Desktop y Server por
Wi-Fi. EVO funciona sin cuenta ni servicios en la nube.

[![Validación de EVO](https://github.com/moder-io/evo/actions/workflows/ci.yml/badge.svg?branch=main)](https://github.com/moder-io/evo/actions/workflows/ci.yml)

[Descargas](https://github.com/moder-io/evo/releases/latest) · [Componentes](#componentes) · [Arquitectura](#arquitectura)

## Descargar y configurar

| Si quieres instalar… | Empieza por… |
| --- | --- |
| La app de Android | Descarga `EvoWatch.apk` y sigue el [emparejamiento](#mobile). La app requiere Android 8.0 o posterior. |
| El agente de Windows | Descarga `EVO-Desktop.exe` y sigue la [configuración en Windows](#desktop). |
| El reloj o el servidor Debian | Descarga el archivo de código fuente de la versión y sigue los pasos para [Watch](#watch) o [Server](#server). |

La [publicación de GitHub](https://github.com/moder-io/evo/releases/latest) incluye `SHA256SUMS.txt` y los avisos de terceros en un archivo separado. Se puede consultar el [procedimiento de publicación](docs/publicacion.md) para verificar los artefactos.

## Componentes

| Componente | Código | Función |
| --- | --- | --- |
| Watch | [Firmware Arduino](examples/arduino/Smartwatch_EVO/) | Esferas, RTC, batería, temporizador, cronómetro y panel de control |
| Mobile | [Proyecto Android](android/EvoWatch/) | Emparejamiento, configuración y estado por BLE |
| Desktop | [Aplicación Windows](desktop_agent/) | GUI, bandeja, telemetría, multimedia, presentaciones y aplicaciones permitidas |
| Server | [Servicio Debian](server/) | Métricas del sistema, estado de EVO, alertas y control opcional |
| Tooling | [Validación y empaquetado](tools/) | Versiones, contratos, pruebas y artefactos de release |

## Arquitectura

```mermaid
flowchart LR
    M["Mobile · Android"] <-->|"Bluetooth LE · configuración y estado"| W["Watch · ESP32-S3"]
    W <-->|"HTTP en LAN · estado y acciones"| D["Desktop · Windows"]
    W <-->|"HTTP en LAN · métricas y acciones"| S["Server · Debian"]
```

Mobile escribe los ajustes por BLE. Watch conserva los ajustes y consulta a los dos agentes por Wi-Fi. Las credenciales de lectura y control tienen funciones separadas en el [protocolo](#protocolo-y-seguridad).

## Watch

La placa objetivo es Waveshare ESP32-S3 Touch AMOLED 2.06 con pantalla CO5300 de 410 × 502,
touch FT3168, RTC PCF85063 y PMIC AXP2101. Las librerías del firmware están en
[`examples/arduino/libraries`](examples/arduino/libraries/).

Compila con Arduino CLI 1.5.1 y Arduino-ESP32 3.3.11 desde la raíz del repositorio.

```sh
arduino-cli compile --build-path .build/Smartwatch_EVO --jobs 1 --fqbn esp32:esp32:waveshare_esp32_s3_touch_amoled_206 --board-options PartitionScheme=max_app_32MB --libraries examples/arduino/libraries examples/arduino/Smartwatch_EVO
```

Para cargar el firmware, consulta el puerto con `arduino-cli board list` y sustituye
`PUERTO_DEL_RELOJ` en el comando. Usa la misma definición de placa y partición que en el build.

```sh
arduino-cli upload -p PUERTO_DEL_RELOJ --fqbn esp32:esp32:waveshare_esp32_s3_touch_amoled_206 --board-options PartitionScheme=max_app_32MB --input-dir .build/Smartwatch_EVO examples/arduino/Smartwatch_EVO
```

Después de cargar, reactiva Bluetooth en la pantalla Conexión del reloj y reconecta Mobile.
Los ajustes de pantalla, Wi-Fi y servicios se conservan en NVS cuando se mantiene la partición
y se evita borrar la flash. El firmware consulta HTTP fuera del renderizado y reduce la actividad
de la pantalla y el Wi-Fi cuando el reloj permanece apagado.

## Mobile

Instala JDK 17 y Android SDK 35. La app requiere Android 8.0 o posterior. Desde `android/EvoWatch` ejecuta lo siguiente en Linux o macOS.
En Windows, usa `.\gradlew.bat` en lugar de `./gradlew`.

```sh
./gradlew testDebugUnitTest lintDebug assembleDebug assembleRelease
```

Los APK quedan en `app/build/outputs/apk/`. Instala el APK debug en un teléfono Android, habilita
Bluetooth en el reloj y sigue el emparejamiento con el PIN que muestra Watch. En Mobile puedes
configurar Wi-Fi, hora, pantalla y las URL HTTP LAN de Desktop y Server. El puerto habitual
es 9443 para Desktop y 8443 para Server. Las credenciales se introducen en Mobile y viajan al
reloj por BLE. Si Watch conserva una URL HTTPS antigua, vuelve a guardar su URL HTTP desde
Mobile. En Server, dejar vacíos los campos de token conserva los valores existentes.

## Desktop

En Windows, ejecuta desde la raíz:

```powershell
python -m pip install -r desktop_agent/requirements-desktop.txt
python -m unittest discover -s desktop_agent -p "test_*.py"
.\desktop_agent\build_evo_desktop.ps1
```

Abre el EXE de `desktop_agent/dist`. El asistente guarda la configuración y genera los tokens
en `%LOCALAPPDATA%\EVO Desktop`. Configura los permisos y la lista de aplicaciones en la GUI.
Usa la IPv4 LAN del PC en Mobile y limita TCP 9443 al perfil Private y a `LocalSubnet`.
`desktop_agent/tools/install_evo_desktop_firewall.ps1` instala esa regla en Windows.
`desktop_agent/build_evo_desktop_installer.ps1` genera el instalador con Inno Setup 6.

`tools/validate_evo_pc.ps1` comprueba la respuesta 401 sin credenciales, la lectura autenticada
y los campos de telemetría. Recibe la ruta al archivo de token mediante `-ReadTokenFile`.

## Server

La API usa Python 3 y systemd en Debian. Mide CPU, memoria, el sistema de archivos raíz (`/`),
red y tiempo de actividad. Publica la temperatura cuando encuentra un sensor compatible y
supervisa `evo-stats.service` para evaluar la salud del agente. En Intel usa las lecturas
de paquete o núcleo de `coretemp`. En AMD con `k10temp` prioriza `Tdie` y, si falta,
usa el mayor valor de `Tccd`. Si solo hay `Tctl`, la temperatura queda sin datos.

Ejecuta desde la raíz del repositorio en el servidor:

```sh
getent passwd evo-stats || sudo useradd --system --user-group --no-create-home --shell /usr/sbin/nologin evo-stats
sudo install -d -m 0755 /usr/local/lib/evo-stats
sudo install -d -m 0750 -o root -g evo-stats /etc/evo-stats
sudo install -m 0644 server/evo_stats_server.py /usr/local/lib/evo-stats/
sudo install -m 0644 server/evo-stats.service /etc/systemd/system/
```

Guarda dos valores aleatorios distintos de al menos 32 caracteres en
`/etc/evo-stats/api-token` y `/etc/evo-stats/control-token`. Asigna los archivos a
`root:evo-stats` con modo `0640`. Si actualizas una instalación anterior, conserva los
valores existentes en las nuevas rutas para que el reloj siga autenticándose.
Restringe TCP 8443 a tu LAN y activa el servicio con `sudo systemctl daemon-reload` seguido de
`sudo systemctl enable --now evo-stats.service`. En Mobile, configura la URL real del servidor
y la ruta `/api/v1/stats`.

Para habilitar reinicio y apagado, instala las dos unidades `server/evo-control-*.service` en
`/etc/systemd/system/` y la regla `server/evo-control-systemd.rules` en
`/etc/polkit-1/rules.d/60-evo-control-systemd.rules`, ambas con propietario root y modo 0644.
Recarga systemd. Si usas otra cuenta, ajusta la unidad, la regla y los permisos de los tokens.
Para actualizar, guarda una copia local del servicio desplegado, sustituye el código y verifica
el servicio con una lectura autenticada antes de dar por terminada la actualización.

Para adaptar las alertas de Server, añade `--disk-alert 85 95 --temperature-alert 75 90`
al comando `ExecStart` de la unidad local de systemd. Cada par indica los umbrales de
aviso y crítico, en porcentaje para disco y grados Celsius para CPU. Sin estas opciones
se aplican 90/95 % y 80/90 °C. Tras editar la unidad, recarga systemd y reinicia el servicio.

## Diagnóstico de conexión

Desde un equipo en la misma LAN, ejecuta estas comprobaciones según el agente configurado.
Sustituye las direcciones de ejemplo y la ruta al archivo de token de lectura.

```sh
python tools/evo_status.py desktop http://192.168.1.20:9443 --token-file ruta/al/token-de-lectura
python tools/evo_status.py server http://192.168.1.21:8443 --token-file ruta/al/token-de-lectura --json
python tools/evo_status.py server http://192.168.1.21:8443 --token-file ruta/al/token-de-lectura --summary --timeout 3 --max-disk 90
```

El diagnóstico comprueba que el agente rechaza lecturas anónimas y devuelve telemetría en
`schema: 1` con el token de lectura. Con `--json` imprime la respuesta completa para revisar
métricas o integrarla en scripts. Un fallo devuelve un código de salida distinto de cero.
Usa `--summary` para obtener los porcentajes de CPU, memoria y disco, la duración de las
dos consultas en milisegundos y los límites incumplidos. Los límites opcionales
`--max-cpu`, `--max-memory` y `--max-disk` devuelven código 2 cuando una métrica
supera el umbral o falta. Los errores de conexión, autenticación y esquema devuelven código 1.

Usa `--count` y `--interval` para repetir la comprobación con una pausa en segundos.
La pausa mínima es de 0,5 segundos en Desktop y de 1 segundo en Server.
En modo JSON se imprime un objeto por comprobación completada, en líneas separadas.
El código final es 1 si alguna comprobación falla por conexión, autenticación o esquema,
y 2 si solo se incumplen límites. `--max-duration-ms` limita la duración de las dos
consultas juntas. En Server, `--fail-on-critical` devuelve código 2 cuando hay alertas
críticas activas o no está disponible su recuento.

El resumen incluye `uptime_seconds` en ambos agentes. En Server también muestra
`temperature_c`, `active_alerts` y `critical_alerts`. Un valor ausente aparece como
`null`. Para detectar un arranque reciente usa `--min-uptime` en segundos.
En Server, `--max-temperature` fija un límite en °C y `--require-service evo-stats`
comprueba que el servicio esté en línea. Estos controles devuelven 2 si falta el dato
solicitado o se incumple la condición. Con `--fail-fast` la serie termina al primer fallo.

Por ejemplo, para comprobar durante seis muestras que el servidor lleva al menos cinco
minutos encendido, su servicio está en línea y la CPU no supera los 85 °C, usa

```sh
python tools/evo_status.py server http://192.168.1.21:8443 --token-file ruta/al/token-de-lectura --summary --count 6 --min-uptime 300 --require-service evo-stats --max-temperature 85 --fail-fast
```

Para vigilar la latencia y las alertas críticas, usa

```sh
python tools/evo_status.py server http://192.168.1.21:8443 --token-file ruta/al/token-de-lectura --summary --count 6 --interval 10 --max-duration-ms 2000 --fail-on-critical
```

En Desktop, **Inicio → Exportar CSV** guarda las últimas 90 muestras disponibles de
CPU y RAM con hora UTC. Los valores ausentes aparecen como celdas vacías y como
huecos en el gráfico.

En Desktop, **Seguridad → Copiar URL LAN** copia la dirección base que puedes introducir en
Mobile. En Mobile, **Compartir diagnóstico**, en la tarjeta de Watch, abre el menú de Android
con un informe del estado de Bluetooth, la versión y los indicadores de configuración.
El informe excluye credenciales, direcciones y nombres de red.

## Protocolo y seguridad

Mobile usa BLE GATT con LE Secure Connections, MITM y bonding. Serializa las escrituras GATT
y vacía la cola tras un error o una desconexión. Watch y Mobile solicitan MTU 517.
`SERVER_REFRESH` inicia la consulta asíncrona y Watch emite un `SERVER_STATUS` específico al
completarla. `PC_REFRESH` y `PC_STATUS` cumplen una función equivalente para Desktop.

`STATUS` envía campos `CLAVE=VALOR` separados por punto y coma. Excluye URLs, contraseñas y tokens.
La configuración de Wi-Fi usa `SET_WIFI_SSID_B64` y `SET_WIFI_PASSWORD_B64`, seguidos de
`APPLY_WIFI`. Base64 delimita los datos y BLE protege su transporte. El contrato de mensajes
vive en [Mobile](android/EvoWatch/app/src/main/java/com/evowatch/app/protocol/EvoProtocol.kt) y
[Watch](examples/arduino/Smartwatch_EVO/connectivity_service.cpp).

| Destino | Método y ruta | Credencial |
| --- | --- | --- |
| Server | `GET /api/v1/stats` | Lectura |
| Server | `POST /api/v1/alerts/<id>/ack` | Control |
| Server | `POST /api/v1/control/reboot`, `POST /api/v1/control/shutdown` | Control, permiso local y confirmación |
| Desktop | `GET /api/v1/status`, `GET /api/v1/device` | Lectura |
| Desktop | `POST /api/v1/action/<acción>` | Control y permiso local |

Las APIs usan `schema: 1` y `Authorization: Bearer <token>`. En el formato canónico,
`capabilities` pertenece a la raíz. Server publica `metrics`, `system` y alertas con tiempos
Unix. Desktop publica `telemetry`. Watch puede conservar el último resultado válido en RAM
y marcarlo como antiguo. Desktop exige además `X-EVO-Confirm: hold-1800ms` para reinicio y
apagado. Watch pide una confirmación mantenida antes de enviar estas acciones a Server.

HTTP LAN carece de TLS. Mantén los listeners y tokens dentro de una LAN de confianza, sin
publicar los puertos ni redirigirlos desde Internet. Mobile carece de permiso de Internet y
las acciones remotas son tipadas. Usa **Report a vulnerability** en la pestaña **Security**
si aparece. Si el canal privado de GitHub no está disponible, solicita un canal privado en
una incidencia pública y reserva los detalles técnicos y los registros para ese canal.

## Pruebas y publicación

Con Python 3 y GNU Make, `make check` ejecuta los controles de calidad, el contrato del reloj, el diagnóstico LAN y las pruebas de Server. Usa `make check PYTHON=python` si tu intérprete tiene ese nombre.

Usa Python 3.10 o posterior desde la raíz:

```sh
python tools/check_quality_gates.py
python tools/test_watch_protocol_contract.py
python tools/test_evo_status.py
python -m unittest discover -s server -p 'test_*.py'
```

[GitHub Actions](.github/workflows/ci.yml) prepara esas comprobaciones en Linux y la suite de
Desktop en Windows. Para validar la integración física, empareja Mobile y Watch, aprovisiona
Wi-Fi, solicita un refresco del servidor Debian y confirma que CPU, memoria, disco, temperatura y uptime
llegan completos a Mobile. Las pruebas automáticas simulan las acciones de energía.

El [procedimiento de publicación](docs/publicacion.md) cubre el empaquetado, la firma de
Mobile y la verificación de artefactos.

## Licencias y procedencia

El código propio usa [Apache-2.0](LICENSE), salvo aviso específico. Las dependencias conservan
sus textos y avisos originales. La distribución combinada incluye otras licencias.

| Componente | Versión y licencia principal |
| --- | --- |
| [Soporte de placa Waveshare y referencias de hardware](https://github.com/waveshareteam/ESP32-S3-Touch-AMOLED-2.06) | Base de placa bajo Apache-2.0 salvo aviso específico |
| [LVGL](https://github.com/lvgl/lvgl) | 9.3.0, MIT y avisos internos |
| [Arduino_GFX](https://github.com/moononournation/Arduino_GFX/tree/v1.6.0) | 1.6.0, BSD-2-Clause y avisos de fuentes |
| [Arduino_DriveBus](examples/arduino/libraries/Arduino_DriveBus/) | 1.0.1, [GPL-3.0](examples/arduino/libraries/Arduino_DriveBus/LICENSE) |
| [XPowersLib](https://github.com/lewisxhe/XPowersLib) | 0.3.0, MIT |
| [SensorLib](https://github.com/lewisxhe/SensorsLib) | 0.3.1, MIT |

Arduino_DriveBus forma parte del firmware enlazado. Los paquetes de firmware deben respetar las
obligaciones que correspondan a GPL-3.0 y a las demás dependencias. AndroidX y Compose usan
Apache-2.0. Desktop usa PyInstaller con su excepción de distribución, pystray bajo LGPL-3.0 y
Pillow bajo sus avisos MIT-CMU/HPND. Consulta las licencias de las versiones realmente incluidas
antes de distribuir binarios.
