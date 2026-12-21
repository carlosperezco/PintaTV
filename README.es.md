<p align="center"><img src="assets/icon-256.png" width="128" alt="Logo de PintaTV"></p>

# PintaTV

**Convierte un PC en un televisor que recibe vídeos, música e imágenes de la red local.**
PintaTV es un *receptor multimedia* (Media Renderer) compatible con UPnP AV / DLNA para
Windows y Linux, con mando a distancia desde el navegador. Forma parte de
[DonatellaTech](https://donatellatech.com/).

[English](README.md) · [Italiano](README.it.md) · Página: <https://donatellatech.com/Pinta/>

---

## Qué hace

- Aparece en la red como un televisor: cualquier transmisor UPnP/DLNA (aplicaciones del
  móvil, VLC, servidores multimedia, [PintaCast](https://github.com/carlosperezco/PintaCast))
  puede enviarle contenido.
- Reproduce lo que recibe con **mpv**: vídeo, música, imágenes y emisiones de red
  (HLS `.m3u8`, HTTP).
- **Mando web** en `http://<pc>:39520/`: reproducir/pausa, avance, volumen, pistas de audio
  y subtítulos, tamaño y retraso de subtítulos, velocidad, apagado programado y la cola del
  PintaCast que está transmitiendo.
- Con PintaCast como transmisor: cola compartida, aviso real de *fin del contenido*,
  elección de pistas y control desde varios PC y móviles a la vez.
- Interfaz en español, inglés e italiano.

<p align="center"><img src="screenshots/pintatv.png" width="720" alt="PintaTV esperando contenido, con la ventana de preferencias"></p>

## Sin binarios: se compila

Este repositorio publica **solo el código fuente**. PintaTV reproduce con *libmpv*, y las
versiones de mpv/FFmpeg de MSYS2 y de la mayoría de distribuciones Linux se compilan con
opciones GPL. Un binario de PintaTV que las incluyera tendría que distribuirse con la GPL,
junto con decodificadores cuya situación de patentes cambia según el país. Por eso cada
persona compila PintaTV con las bibliotecas de su propio sistema:

- El código de PintaTV sigue siendo MIT.
- Los decodificadores (FFmpeg) vienen de su sistema o distribución, con sus propias condiciones.

PintaCast, el transmisor, no decodifica contenido y **sí** tiene instalador.

## Compilar

### Windows (MSYS2, terminal *UCRT64*)

1. Instale MSYS2 desde <https://www.msys2.org/> y abra **MSYS2 UCRT64**.
2. Instale las herramientas y bibliotecas:
   ```bash
   pacman -S --needed git mingw-w64-ucrt-x86_64-toolchain mingw-w64-ucrt-x86_64-cmake \
       mingw-w64-ucrt-x86_64-ninja mingw-w64-ucrt-x86_64-pkgconf \
       mingw-w64-ucrt-x86_64-gtk3 mingw-w64-ucrt-x86_64-mpv
   ```
3. Descargue y compile:
   ```bash
   git clone https://github.com/carlosperezco/PintaTV.git
   cd PintaTV
   cmake -S . -B build -G Ninja
   cmake --build build
   ./build/pintatv.exe
   ```
4. La primera vez, el Firewall de Windows pide permiso de red: permítalo en **redes
   privadas**. Si no, ningún transmisor verá el TV.

### Linux (Debian/Ubuntu)

```bash
sudo apt install build-essential cmake ninja-build pkg-config libgtk-3-dev libmpv-dev
git clone https://github.com/carlosperezco/PintaTV.git
cd PintaTV
cmake -S . -B build -G Ninja && cmake --build build
./build/pintatv
```

También compila en una Raspberry Pi (Raspberry Pi OS de 64 bits) con las mismas órdenes.

### Línea de órdenes

```
pintatv --version | --help | --list
pintatv --headless          sin ventana ni vídeo: reproductor simulado (pruebas de red)
pintatv --name "Salón" --port 39520 --verbose
```

## Uso

1. Abra PintaTV en el PC conectado a la pantalla. Muestra su nombre en la red.
2. En un móvil o PC de la **misma red**, elíjalo como dispositivo de reproducción
   (en PintaCast, VLC, una aplicación de servidor multimedia…).
3. Para controlarlo desde el navegador, abra la dirección que aparece en la ventana.

## Privacidad: lo mínimo indispensable

PintaTV no tiene cuentas, nube, telemetría ni publicidad, y solo se comunica con
dispositivos de su red local. **No guarda listas de reproducción, historial ni nada sobre lo
que se reproduce.** Su único archivo es `settings.conf`:

- Windows: `%APPDATA%\DonatellaTech\PintaTV\`
- Linux: `~/.config/donatellatech/pintatv/`

Contiene el nombre en la red, un identificador aleatorio del dispositivo (lo exige UPnP),
el puerto, el idioma, la interfaz de red, las opciones de pantalla completa y el volumen.

## Arquitectura

```
core/        vtvcore: biblioteca de red y protocolos sin interfaz (la usa también Android)
  include/     API pública
  src/         bucle de eventos, servidor y clientes HTTP/1.1 + WebSocket, XML/JSON, SSDP
  web/         la página del mando web
  receivers/   una carpeta por protocolo receptor; cada uno se registra solo
    dlna/        UPnP AV MediaRenderer: AVTransport, RenderingControl, ConnectionManager
    web/         mando a distancia desde el navegador (WebSocket)
  sender/      vtvsender: descubrimiento, cola y servidor de archivos (lo usa PintaCast)
gui/         ventana GTK 3 y reproductor mpv
app/         punto de entrada, ajustes, línea de órdenes
```

El núcleo funciona en un solo hilo con `poll`/`WSAPoll`. El reproductor es una interfaz
(`IPlayer`) con tres implementaciones: mpv (PC), ExoPlayer (Android) y un reproductor
simulado para las pruebas. La descripción completa está en [ARQUITECTURA.md](ARQUITECTURA.md).

**Sobre el prefijo `vtv`:** las bibliotecas y espacios de nombres internos (`vtvcore`,
`vtvsender`, `vtv::`) conservan el nombre de trabajo del proyecto, *VirtualTV*. Cambiarlos
tocaría todos los archivos y los enlaces de Android sin ningún beneficio, así que se quedan.

## Protocolos y normas

UPnP Device Architecture (SSDP, SOAP, GENA), UPnP AV MediaRenderer (AVTransport:1,
RenderingControl:1, ConnectionManager:1), DIDL-Lite, RFC 6455 (WebSocket), FIPS 180-4
(SHA-1). PintaTV añade una extensión opcional (`X_RemoteControl`) que usan otras
aplicaciones de DonatellaTech para un control más completo; los transmisores comunes la ignoran.

*DLNA® es una marca de la Digital Living Network Alliance. PintaTV no está certificado por
DLNA; es compatible con dispositivos UPnP AV / DLNA.*

## El nombre

*Pinta* rinde homenaje a *Chelonoidis abingdonii*, la tortuga gigante de la isla Pinta, en
Galápagos. Su último individuo conocido, el Solitario George, murió en 2012. El logo es una
tortuga cuyo caparazón es una pantalla.

## Licencia

[MIT](LICENSE) — Copyright (c) 2026 Carlos N. Perez-Montenegro (DonatellaTech).
Bibliotecas de terceros: [THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md).

## Apoyar el proyecto

Si PintaTV le resulta útil, puede [invitar a un café](https://buymeacoffee.com/carlosnperezm).
Es una donación voluntaria: no da derecho a soporte ni prioridad ni funciones nuevas, y no
se entiende como pago ni como suscripción a un servicio.

Errores y sugerencias: [issues](https://github.com/carlosperezco/PintaTV/issues) ·
contacto: contacto@donatellatech.com
