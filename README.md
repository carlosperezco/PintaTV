<p align="center"><img src="assets/icon-256.png" width="128" alt="PintaTV logo"></p>

# PintaTV

**Turn a PC into a TV that receives videos, music and pictures from your local network.**
PintaTV is a UPnP AV / DLNA-compatible *media renderer* for Windows and Linux, with a
browser remote control. It is part of [DonatellaTech](https://donatellatech.com/).

[Español](README.es.md) · [Italiano](README.it.md) · Website: <https://donatellatech.com/Pinta/>

---

## What it does

- Appears on the network as a TV: any UPnP/DLNA sender (phone apps, VLC, media servers,
  [PintaCast](https://github.com/carlosperezco/PintaCast)) can send media to it.
- Plays what it receives with **mpv**: video, music, pictures and network streams
  (HLS `.m3u8`, HTTP).
- **Web remote control** at `http://<pc>:39520/`: play/pause, seek, volume, audio and
  subtitle tracks, subtitle size and delay, speed, sleep timer, and the play queue of the
  PintaCast that is sending.
- With PintaCast as sender: shared queue, real *end of media* events, audio/subtitle
  track selection and remote control from several PCs and phones at once.
- Interface in English, Spanish and Italian.

<p align="center"><img src="screenshots/pintatv.png" width="720" alt="PintaTV waiting for content, with the preferences window"></p>

## No binaries: build it yourself

This repository publishes **source code only**. PintaTV plays media through *libmpv*,
and the mpv/FFmpeg builds available on MSYS2 and on most Linux distributions are
compiled with GPL options. A PintaTV binary bundling them would have to be distributed
under the GPL, together with media decoders whose patent status varies by country.
Instead, everyone builds PintaTV with the libraries of their own system:

- PintaTV's own code stays MIT.
- The decoders (FFmpeg) come from your system or distribution, under their own terms.

PintaCast, the sender, does not decode media and **does** have an installer.

## Build

### Windows (MSYS2, *UCRT64* terminal)

1. Install MSYS2 from <https://www.msys2.org/> and open **MSYS2 UCRT64**.
2. Install the tools and libraries:
   ```bash
   pacman -S --needed git mingw-w64-ucrt-x86_64-toolchain mingw-w64-ucrt-x86_64-cmake \
       mingw-w64-ucrt-x86_64-ninja mingw-w64-ucrt-x86_64-pkgconf \
       mingw-w64-ucrt-x86_64-gtk3 mingw-w64-ucrt-x86_64-mpv
   ```
3. Download and build:
   ```bash
   git clone https://github.com/carlosperezco/PintaTV.git
   cd PintaTV
   cmake -S . -B build -G Ninja
   cmake --build build
   ./build/pintatv.exe
   ```
4. The first time, Windows Firewall asks for network access: allow it on **private
   networks**. Otherwise no sender will see the TV.

### Linux (Debian/Ubuntu)

```bash
sudo apt install build-essential cmake ninja-build pkg-config libgtk-3-dev libmpv-dev
git clone https://github.com/carlosperezco/PintaTV.git
cd PintaTV
cmake -S . -B build -G Ninja && cmake --build build
./build/pintatv
```

It also builds on a Raspberry Pi (Raspberry Pi OS 64-bit) with the same commands.

### Command line

```
pintatv --version | --help | --list
pintatv --headless          no window or video: simulated player (network tests)
pintatv --name "Living room" --port 39520 --verbose
```

## Use

1. Start PintaTV on the PC connected to the screen. It shows its network name.
2. On a phone or PC on the **same network**, choose it as the playback device
   (in PintaCast, VLC, a media server app…).
3. To control it from a browser, open the address shown in the window.

## Privacy: the minimum indispensable

PintaTV has no accounts, no cloud, no telemetry and no ads, and it only talks to devices
on your local network. It **does not store playlists, history or anything about what you
play**. Its only file is `settings.conf`:

- Windows: `%APPDATA%\DonatellaTech\PintaTV\`
- Linux: `~/.config/donatellatech/pintatv/`

It holds the network name, a random device identifier (required by UPnP), the port,
the language, the network interface, the full-screen options and the volume.

## Architecture

```
core/        vtvcore: network and protocol library without interface (also used by Android)
  include/     public API
  src/         event loop, HTTP/1.1 + WebSocket server and clients, XML/JSON, SSDP
  web/         the browser remote page
  receivers/   one folder per receiver protocol; each registers itself
    dlna/        UPnP AV MediaRenderer: AVTransport, RenderingControl, ConnectionManager
    web/         browser remote control (WebSocket)
  sender/      vtvsender: discovery, queue and file server (used by PintaCast)
gui/         GTK 3 window and the mpv player
app/         entry point, settings, command line
```

The core runs on a single thread with `poll`/`WSAPoll`. The player is an interface
(`IPlayer`) with three implementations: mpv (PC), ExoPlayer (Android) and a simulated
player for tests. The full description is in [ARQUITECTURA.md](ARQUITECTURA.md)
(Spanish).

**About the `vtv` prefix:** the internal libraries and namespaces (`vtvcore`,
`vtvsender`, `vtv::`) keep the project's working name, *VirtualTV*. Renaming them would
touch every file and the Android bindings without any benefit, so they stay.

## Protocols and standards

UPnP Device Architecture (SSDP, SOAP, GENA), UPnP AV MediaRenderer (AVTransport:1,
RenderingControl:1, ConnectionManager:1), DIDL-Lite, RFC 6455 (WebSocket), FIPS 180-4
(SHA-1). PintaTV adds an optional extension (`X_RemoteControl`) that other DonatellaTech
apps use for richer control; ordinary senders ignore it.

*DLNA® is a trademark of the Digital Living Network Alliance. PintaTV is not certified by
DLNA; it is compatible with UPnP AV / DLNA devices.*

## The name

*Pinta* honours *Chelonoidis abingdonii*, the Pinta Island giant tortoise of the
Galápagos. Its last known individual, Lonesome George, died in 2012. The logo is a
tortoise whose shell is a screen.

## License

[MIT](LICENSE) — Copyright (c) 2026 Carlos N. Perez-Montenegro (DonatellaTech).
Third-party libraries: [THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md).

## Support the project

If PintaTV is useful to you, you can [buy me a coffee](https://buymeacoffee.com/carlosnperezm).
It is a voluntary donation: it does not entitle you to support, priority or new features,
and it is not a payment or a subscription to a service.

Bugs and suggestions: [issues](https://github.com/carlosperezco/PintaTV/issues) ·
contact: contacto@donatellatech.com
