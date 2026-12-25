# Changelog

Formato basado en [Keep a Changelog](https://keepachangelog.com/es-ES/1.1.0/);
versionado semántico.

## [Sin publicar]
- Núcleo del transmisor (`vtvsender`): grupo de dispositivos («enviar a varios») con sincronía
  (`Sender::setGroup`, `Status::group`). Las búsquedas a PintaTV van por su canal, con décimas.
  El receptor no cambia.
- Linux: paquetes para el PPA de Ubuntu (`ppa:osirisco/pinta`): carpeta `debian/` y script
  `empaquetar_ppa.sh` (incluye el núcleo del submódulo en el archivo .orig).
- Linux: entrada en el menú de aplicaciones (`packaging/linux/pintatv.desktop`), iconos en el tema
  `hicolor`, ficha AppStream y página de manual `pintatv(1)`.

## [1.0.0] — 2026-12-21
- Capturas de pantalla en `screenshots/` y en los README.
- Primera versión pública. Se publica solo el código fuente (sin binario: libmpv/FFmpeg con opciones GPL).
- README en inglés, español e italiano; enlace a la página https://donatellatech.com/Pinta/ en «Acerca de».

### 0.0.1 — desarrollo (resumen del trabajo previo)
- Nombre definitivo: **PintaTV** (receptor) y **PintaCast** (transmisor), en honor a la tortuga de la isla Pinta (*Chelonoidis abingdonii*).
- Núcleo en C++17 sin dependencias:
  - bucle de eventos (`poll`/`WSAPoll`);
  - servidor HTTP/1.1, WebSocket y cliente HTTP asíncrono;
  - lectores XML y JSON;
  - ajustes e idiomas.
- Receptor UPnP AV / DLNA Media Renderer:
  - anuncio SSDP;
  - AVTransport, RenderingControl y ConnectionManager;
  - eventos GENA con `LastChange`.
- Control remoto web (página + WebSocket) en español, inglés e italiano.
- Aplicación de PC con GTK 3 y libmpv:
  - pantalla de espera;
  - pantalla completa automática;
  - teclado;
  - preferencias.
- Corrección: un Play que llegaba justo después de SetAVTransportURI volvía a cargar el contenido.
- Logo provisional (tortuga con caparazón-pantalla): icono de la ventana y del .exe, con datos de versión.
- Pistas de audio y subtítulos: lista, selección (control web, transmisor y teclas B/V) y subtítulos externos.
- Envío de archivos grandes con rangos desde el servidor HTTP del núcleo; cliente HTTP completo y cliente WebSocket.
- Núcleo del transmisor (`vtvsender`): descubrimiento, control DLNA, servidor de archivos y cola.
- Modo `--headless` con reproductor simulado y script `tools/test_dlna.py`.
- Contador de finales naturales (`ended`): un Stop desde cualquier aparato ya no hace avanzar la cola de PintaCast.
- Velocidad de reproducción, tamaño y retraso de subtítulos (mpv: los tres; Android: velocidad y tamaño). No se guardan.
- Temporizador de apagado: «al terminar este» o a los N minutos.
- Anuncio del dueño de la cola (`owner`) para la cola compartida entre PintaCast; el control web la muestra y la maneja.
- Control web: velocidad, subtítulos, apagado y cola.
- Reproductor simulado: termina los enlaces con «durN» a los N segundos (pruebas de la cola).
