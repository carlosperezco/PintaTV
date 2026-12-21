# PintaTV — Arquitectura

Aplicación de DonatellaTech que convierte un PC (y más adelante un móvil o tableta
Android) en un **televisor que recibe contenido por la red local**.

Estado: **0.0.1 (desarrollo)**. Este documento recoge las decisiones acordadas.

---

## 1. Alcance

### Qué es un "TV" en la red
"Cast" no es un único protocolo. Esta es la situación de cada uno:

| Protocolo | Quién lo usa | Decisión |
|---|---|---|
| **UPnP AV / DLNA Media Renderer** (SSDP + HTTP + SOAP + GENA) | "Transmitir a dispositivo" de Windows, BubbleUPnP, Web Video Caster, LocalCast, Kodi y muchas apps de "cast to TV" | **Sí: protocolo principal** |
| Control web propio (HTTP + WebSocket) | Cualquier navegador de la red | **Sí: incluido en la 1.0** |
| Google Cast (botón Cast de Android, Chrome, YouTube) | Android, Chrome | **No.** El emisor exige un certificado firmado por Google. |
| DIAL | YouTube y Netflix (antes) | No: solo abre apps; luego cada una usa su protocolo cerrado. |
| AirPlay | iPhone, Mac | Más adelante (en estudio). |
| Miracast | Algunos Android y Windows | Fuera de alcance (Wi-Fi Direct). |

### Versión 1.0 (PC)
- Renderer DLNA completo:
  - AVTransport: SetAVTransportURI, SetNextAVTransportURI, Play, Pause, Stop, Seek, Next, Previous y consultas.
  - RenderingControl: volumen y silencio.
  - ConnectionManager.
  - Eventos `LastChange`.
- Vídeo, audio e imágenes (todo lo que reproduce mpv/FFmpeg).
- Control web: pegar un enlace directo, reproducir/pausar, buscar, volumen, pistas,
  tamaño y retraso de subtítulos, velocidad, temporizador de apagado y la cola del PintaCast
  que envió (verla, elegir, anterior/siguiente).
- Pantalla de espera con nombre, estado y dirección del control web; pantalla completa al reproducir.
- Ajustes: nombre en la red, puerto, interfaz de red, idioma (es/en/it), pantalla completa.
- Windows y Linux.

### Fuera de alcance de la 1.0
Google Cast, contenido con DRM (Netflix, etc.), duplicación de pantalla, Miracast,
enlaces de YouTube u otras páginas (solo enlaces directos a archivos o emisiones).

---

## 2. Repositorios y carpetas

Dos repositorios:

```
PintaTV/
├── PC/            Repositorio 1: core + aplicación de PC (este)
├── Android/       Repositorio 2: aplicación Android (usa PC/core)
├── webPC/         Página web (fuera de los repositorios)
└── webAndroid/
```

El repositorio Android incluirá `core/` como submódulo de git (o con una ruta relativa
en CMake), sin copiarlo.

### Estructura del repositorio PC

```
PC/
├── CMakeLists.txt          Versión del proyecto (único sitio), opciones, recursos
├── app/                    Punto de entrada y ajustes del usuario
│   ├── main.cpp
│   ├── app_settings.*
│   └── version.h.in
├── core/                   ⇒ libvtvcore: C++17 puro, sin GTK (compartido con Android)
│   ├── include/vtvcore/    API pública
│   ├── src/                Red, bucle de eventos, HTTP, WebSocket, XML, JSON, sesión
│   ├── receivers/          Protocolos; cada uno se registra solo
│   │   ├── dlna/           SSDP, SCPD, Media Renderer
│   │   └── web/            Control web
│   └── web/remote.html     Página del control web (sin dependencias externas)
├── gui/                    GTK 3 + libmpv (solo PC)
│   ├── main_window.*
│   ├── mpv_player.*        Implementación de IPlayer con libmpv
│   └── settings_dialog.*
├── assets/                 Logo e iconos (SVG, PNG, ICO), generados por tools/logo/gen.py
├── config/app.conf         Título, nombre y puerto por defecto
├── lang/{es,en,it}.lang    Traducciones (mismas claves en los tres)
└── tools/
    ├── test_dlna.py        Prueba de protocolos (Python estándar)
    └── logo/gen.py         Genera el logo y los iconos de PC y Android
```

---

## 3. Diseño del núcleo

```
        ┌─────────────── hilo del núcleo (EventLoop, poll) ───────────────┐
 red ──►│ HttpServer ─┬─► DlnaRenderer (SOAP, GENA) ◄── SsdpServer (UDP)  │
        │             └─► WebRemote (página + WebSocket)                  │
        │                        │                                        │
        │                  MediaSession  (estado común)                   │
        └────────────────────────┼────────────────────────────────────────┘
                                 │ IPlayer (seguro entre hilos)
                   ┌─────────────┴─────────────┐
               MpvPlayer (PC)          ExoPlayer vía JNI (Android)
```

- **Un solo hilo de red** con `poll()`/`WSAPoll()`: sin un hilo por conexión ni cerrojos
  en el camino de los datos. Otros hilos solo usan `EventLoop::post()`.
- **`IPlayer`** separa el núcleo del reproductor. El núcleo no sabe si reproduce mpv
  o ExoPlayer.
- **`MediaSession`** guarda el estado común (contenido actual y siguiente, estado,
  volumen). Todos los receptores la usan, así que DLNA y el control web ven siempre lo mismo.
- **Receptores que se registran solos** (`VTV_REGISTER_RECEIVER`). Para añadir AirPlay
  basta con un archivo nuevo en `core/receivers/`. Se compilan como biblioteca OBJECT
  para que el enlazador no los descarte.
- **`Core`** es la fachada: `start(config)`, `stop()`, `restart()`. La aplicación de PC
  y la de Android solo necesitan esta clase y un `IPlayer`.

### Pistas de audio y subtítulos
- `IPlayer` informa de las pistas (`tracks()`) y permite elegir una (`selectTrack()`).
  mpv usa `track-list`, `aid` y `sid`; ExoPlayer usa `Tracks` y `TrackSelectionOverride`.
- Los **subtítulos externos** llegan en el DIDL-Lite: `<res>` adicionales de tipo subtítulo y
  `sec:CaptionInfoEx`. El primero queda seleccionado.
- El **control web** muestra las pistas y permite elegirlas. Los mismos mensajes los usa el transmisor:
  `{"cmd":"audio","id":N}`, `{"cmd":"subtitle","id":N}` (−1 = desactivados).
- La descripción DLNA incluye `<vtv:X_RemoteControl>/ws</vtv:X_RemoteControl>`: así el
  transmisor reconoce a PintaTV. Los demás controladores ignoran ese elemento.

### Ajustes de la sesión (no se guardan)
- `IPlayer::capabilities()` dice qué admite cada reproductor: velocidad, tamaño y retraso de
  subtítulos. mpv admite los tres; ExoPlayer, velocidad y tamaño. Los controles que no se
  admiten no se muestran.
- Mensajes: `{"cmd":"speed","value":1.25}`, `{"cmd":"subScale","value":1.2}`,
  `{"cmd":"subDelay","value":-0.5}`. El retraso vuelve a 0 con cada contenido nuevo.
- **Temporizador de apagado** en `MediaSession`: `{"cmd":"sleep","mode":"after_current"}`
  (al terminar este, la cola no avanza) o `{"cmd":"sleep","mode":"timer","minutes":30}`.
- Nada de esto se escribe en disco.

### Fin natural frente a Stop, y cola compartida
- `MediaSession` cuenta los **finales naturales** (`ended` en el estado). Un Stop, venga de quien
  venga, no lo incrementa: así PintaCast solo avanza la cola cuando el vídeo termina de verdad.
- **Dueño de la cola:** el PintaCast que envía el contenido avisa con
  `{"cmd":"owner","id":…,"name":…,"url":"ws://ip:39530/queue","uri":<contenido>}`. El estado
  lo publica en `"queue"` mientras se reproduzca ese contenido; una carga nueva lo borra.
  Al cerrarse, PintaCast lo retira (`{"cmd":"owner","clear":true,"id":…}`).
- Otros PintaCast y el **control web** leen ese dato y se conectan directamente a la cola
  del dueño para verla y manejarla. El vídeo nunca pasa por ellos.

### Envío de archivos
El servidor HTTP del núcleo puede enviar archivos grandes por partes, sin cargarlos en memoria,
con `Range` (206/416), `Accept-Ranges` y las cabeceras DLNA. Lo usa el transmisor (`vtvsender`).

### Seguridad
- Solo se aceptan enlaces `http`, `https`, `rtsp`, `rtmp` y `mms`, nunca archivos locales.
- mpv sin youtube-dl, sin scripts ni archivos de configuración del usuario.
- El lector XML no procesa DTD ni entidades externas.
- Límites de tamaño en cabeceras (16 KB), cuerpos (1 MB) y mensajes WebSocket (1 MB).
- Sin autenticación (igual que cualquier TV DLNA): cualquier equipo de la red local
  puede enviar contenido. Más adelante se puede añadir un PIN opcional al control web.

### Rendimiento
Casi todo el coste está en decodificar y dibujar el vídeo, y eso lo hace mpv:
- decodificación por hardware (`hwdec=auto-safe`: D3D11VA en Windows, VAAPI/NVDEC en Linux);
- dibujo con la API de render de mpv directamente en un `GtkGLArea`, sin copias intermedias.

La red solo mueve unos pocos KB por orden. El contenido lo descarga mpv directamente
del emisor, no pasa por el núcleo.

---

## 4. Dependencias

| Biblioteca | Uso | Licencia |
|---|---|---|
| C++17 + sockets del sistema | Todo el núcleo | — |
| GTK 3 | Interfaz de PC | LGPL 2.1+ |
| libmpv (incluye FFmpeg, libplacebo…) | Reproducción | LGPL 2.1+ **si mpv se compila con `-Dgpl=false`**; si no, GPL |
| Media3/ExoPlayer (Android, más adelante) | Reproducción | Apache 2.0 |

Hay que comprobar cómo está compilado el paquete de mpv de MSYS2. Si es GPL, antes de
distribuir el instalador hay dos caminos:
1. compilar una libmpv LGPL;
2. publicar el código fuente y documentarlo en `THIRD_PARTY_NOTICES.md` (sección 3 del
   contexto de DonatellaTech).

El código del proyecto sigue siendo MIT.

---

## 5. Compilar

### Windows (MSYS2, terminal UCRT64)
```bash
pacman -S --needed mingw-w64-ucrt-x86_64-toolchain mingw-w64-ucrt-x86_64-cmake \
    mingw-w64-ucrt-x86_64-ninja mingw-w64-ucrt-x86_64-pkgconf \
    mingw-w64-ucrt-x86_64-gtk3 mingw-w64-ucrt-x86_64-mpv mingw-w64-ucrt-x86_64-python
cd PintaTV
cmake -S . -B build -G Ninja
cmake --build build
./build/pintatv.exe
```
La primera vez, el Firewall de Windows pregunta si se permite el acceso a la red:
hay que permitirlo en **redes privadas**. Si no, nadie verá el TV.

### Linux
```bash
sudo apt install build-essential cmake ninja-build pkg-config libgtk-3-dev libmpv-dev
cmake -S . -B build -G Ninja && cmake --build build
./build/pintatv
```

### Sin interfaz (solo núcleo, para pruebas de red)
```bash
cmake -S . -B build-nogui -G Ninja -DVTV_BUILD_GUI=OFF && cmake --build build-nogui
./build-nogui/pintatv --headless --verbose
```

### Probar los protocolos
Con la aplicación en marcha (con o sin interfaz):
```bash
python tools/test_dlna.py                                   # descubre el TV por SSDP
python tools/test_dlna.py --media http://servidor/video.mp4  # con un vídeo real
```

### Opciones de la línea de órdenes
`--version`, `--help`, `--list`, `--headless`, `--name "Nombre"`, `--port N`, `--verbose`.

### Teclado
| Tecla | Acción |
|---|---|
| F11, F, doble clic | Pantalla completa |
| Esc | Salir de pantalla completa |
| Espacio, K | Reproducir / pausa |
| ← / → | −10 s / +10 s |
| ↑ / ↓ | Volumen |
| M | Silencio |
| S | Detener |
| B | Siguiente pista de audio (como en VLC) |
| V | Siguiente subtítulo, incluido «desactivado» (como en VLC) |

---

## 6. Ajustes del usuario

- Windows: `%APPDATA%\DonatellaTech\PintaTV\settings.conf`
- Linux: `~/.config/donatellatech/pintatv/settings.conf`

Contiene: `name`, `uuid` (se genera una vez, para que los controladores recuerden el TV),
`port`, `interface`, `language`, `fullscreen_on_play`, `start_fullscreen`, `volume`.

---

## 7. Hoja de ruta

| Versión | Contenido |
|---|---|
| 0.0.1 | Núcleo, DLNA, control web, GTK + mpv (esta versión) |
| 0.1.x | Pruebas con controladores reales (Windows, BubbleUPnP, Web Video Caster…) y ajustes de compatibilidad; enviar archivos del móvil desde el control web |
| 0.2.x | Empaquetado Windows (DLL, NSIS, reglas de firewall), README en inglés y español |
| 0.3.x | Android: capa Kotlin + ExoPlayer + core por JNI |
| 0.4.x | Transmisores PC y Android (carpetas `transmisorPC` y `transmisorAndroid`): cola compartida, velocidad, subtítulos, temporizador |
| 1.0.0 | Publicación (nombre definitivo, GitHub, web) |
| Después | AirPlay (estudio), PIN opcional, código QR en la pantalla de espera |
