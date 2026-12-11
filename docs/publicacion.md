# Publicación de EVO OS

`VERSION` es la referencia del producto. `tools/package_release.ps1` crea el paquete de código
mediante `git archive` desde una revisión explícita. Los APK, EXE y firmware compilado se
distribuyen como artefactos de release. Para firmar Android, define `EVO_RELEASE_STORE_FILE`,
`EVO_RELEASE_STORE_PASSWORD`, `EVO_RELEASE_KEY_ALIAS` y `EVO_RELEASE_KEY_PASSWORD` en tu entorno
o propiedades Gradle locales y conserva el keystore fuera del repositorio.

El workflow manual **Empaquetado de apps EVO** genera y prueba el APK de Mobile y el EXE
portable de Desktop. Para ejecutarlo en GitHub Actions, configura los secretos
`EVO_RELEASE_KEYSTORE_BASE64` (keystore codificado en Base64), `EVO_RELEASE_STORE_PASSWORD`
y `EVO_RELEASE_KEY_PASSWORD`. El alias del workflow es `evo-mobile`. Conserva la misma clave
para que Android pueda instalar actualizaciones sobre el APK publicado. Descarga los artefactos
de la ejecución y adjúntalos al release de la versión indicada en `VERSION`.

Si Maven Central devuelve HTTP 429 al resolver dependencias de Android, puedes lanzar
el workflow con `use_maven_mirror` para resolverlas mediante el espejo de Google Cloud.
En local, la opción equivalente es la variable `EVO_MAVEN_CENTRAL_MIRROR=true`.

Ejecuta el workflow sobre el commit que vas a etiquetar. Conserva los avisos y el código
fuente de las dependencias cuando su licencia lo requiera. Adjunta los hashes en
`SHA256SUMS.txt` y comprueba que los archivos publicados coinciden con los descargados
de Actions. Marca las etiquetas con sufijo `-dev` como preliminares.

El workflow fija Python 3.12.10 y usa
[`requirements-release.txt`](../desktop_agent/requirements-release.txt). Si cambias las
versiones de compilación, actualiza los avisos y las fuentes de terceros que se distribuyen
con el EXE.
