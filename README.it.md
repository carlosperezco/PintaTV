<p align="center"><img src="assets/icon-256.png" width="128" alt="Logo di PintaTV"></p>

# PintaTV

**Trasforma un PC in un televisore che riceve video, musica e immagini dalla rete locale.**
PintaTV è un *media renderer* compatibile con UPnP AV / DLNA per Windows e Linux, con
telecomando dal browser. Fa parte di [DonatellaTech](https://donatellatech.com/).

[English](README.md) · [Español](README.es.md) · Sito: <https://donatellatech.com/Pinta/>

---

## Cosa fa

- Si presenta in rete come un televisore: qualsiasi trasmettitore UPnP/DLNA (app per
  telefono, VLC, media server, [PintaCast](https://github.com/carlosperezco/PintaCast))
  può inviargli contenuti.
- Riproduce ciò che riceve con **mpv**: video, musica, immagini e flussi di rete
  (HLS `.m3u8`, HTTP).
- **Telecomando web** su `http://<pc>:39520/`: riproduci/pausa, avanzamento, volume, tracce
  audio e sottotitoli, dimensione e ritardo dei sottotitoli, velocità, spegnimento
  programmato e la coda del PintaCast che sta trasmettendo.
- Con PintaCast come trasmettitore: coda condivisa, avviso reale di *fine del contenuto*,
  scelta delle tracce e controllo da più PC e telefoni insieme.
- Interfaccia in italiano, inglese e spagnolo.

<p align="center"><img src="screenshots/pintatv.png" width="720" alt="PintaTV in attesa di contenuti, con la finestra delle preferenze"></p>

## Niente binari: si compila

Questo repository pubblica **solo il codice sorgente**. PintaTV riproduce con *libmpv*, e le
versioni di mpv/FFmpeg di MSYS2 e della maggior parte delle distribuzioni Linux sono
compilate con opzioni GPL. Un binario di PintaTV che le includesse dovrebbe essere
distribuito con la GPL, insieme a decodificatori la cui situazione brevettuale cambia da
paese a paese. Per questo ognuno compila PintaTV con le librerie del proprio sistema:

- Il codice di PintaTV resta MIT.
- I decodificatori (FFmpeg) provengono dal sistema o dalla distribuzione, con le loro condizioni.

PintaCast, il trasmettitore, non decodifica contenuti e **ha** un programma di installazione.

## Compilare

### Windows (MSYS2, terminale *UCRT64*)

1. Installare MSYS2 da <https://www.msys2.org/> e aprire **MSYS2 UCRT64**.
2. Installare strumenti e librerie:
   ```bash
   pacman -S --needed git mingw-w64-ucrt-x86_64-toolchain mingw-w64-ucrt-x86_64-cmake \
       mingw-w64-ucrt-x86_64-ninja mingw-w64-ucrt-x86_64-pkgconf \
       mingw-w64-ucrt-x86_64-gtk3 mingw-w64-ucrt-x86_64-mpv
   ```
3. Scaricare e compilare:
   ```bash
   git clone https://github.com/carlosperezco/PintaTV.git
   cd PintaTV
   cmake -S . -B build -G Ninja
   cmake --build build
   ./build/pintatv.exe
   ```
4. La prima volta Windows Firewall chiede l'accesso alla rete: consentirlo sulle **reti
   private**. Altrimenti nessun trasmettitore vedrà il TV.

### Linux (Debian/Ubuntu)

```bash
sudo apt install build-essential cmake ninja-build pkg-config libgtk-3-dev libmpv-dev
git clone https://github.com/carlosperezco/PintaTV.git
cd PintaTV
cmake -S . -B build -G Ninja && cmake --build build
./build/pintatv
```

Si compila anche su Raspberry Pi (Raspberry Pi OS a 64 bit) con gli stessi comandi.

### Riga di comando

```
pintatv --version | --help | --list
pintatv --headless          senza finestra né video: lettore simulato (test di rete)
pintatv --name "Soggiorno" --port 39520 --verbose
```

## Uso

1. Avviare PintaTV sul PC collegato allo schermo. Mostra il suo nome in rete.
2. Da un telefono o PC della **stessa rete**, sceglierlo come dispositivo di riproduzione
   (in PintaCast, VLC, un'app media server…).
3. Per controllarlo dal browser, aprire l'indirizzo mostrato nella finestra.

## Privacy: il minimo indispensabile

PintaTV non ha account, cloud, telemetria né pubblicità, e comunica solo con i dispositivi
della rete locale. **Non salva playlist, cronologia né nulla di ciò che si riproduce.** Il suo
unico file è `settings.conf`:

- Windows: `%APPDATA%\DonatellaTech\PintaTV\`
- Linux: `~/.config/donatellatech/pintatv/`

Contiene il nome in rete, un identificativo casuale del dispositivo (richiesto da UPnP), la
porta, la lingua, l'interfaccia di rete, le opzioni di schermo intero e il volume.

## Architettura

```
core/        vtvcore: libreria di rete e protocolli senza interfaccia (usata anche da Android)
  include/     API pubblica
  src/         ciclo di eventi, server e client HTTP/1.1 + WebSocket, XML/JSON, SSDP
  web/         la pagina del telecomando web
  receivers/   una cartella per protocollo ricevente; ognuno si registra da solo
    dlna/        UPnP AV MediaRenderer: AVTransport, RenderingControl, ConnectionManager
    web/         telecomando dal browser (WebSocket)
  sender/      vtvsender: rilevamento, coda e server di file (usato da PintaCast)
gui/         finestra GTK 3 e lettore mpv
app/         punto di ingresso, impostazioni, riga di comando
```

Il nucleo funziona su un solo thread con `poll`/`WSAPoll`. Il lettore è un'interfaccia
(`IPlayer`) con tre implementazioni: mpv (PC), ExoPlayer (Android) e un lettore simulato per
i test. La descrizione completa è in [ARQUITECTURA.md](ARQUITECTURA.md) (in spagnolo).

**Sul prefisso `vtv`:** le librerie e i namespace interni (`vtvcore`, `vtvsender`, `vtv::`)
conservano il nome di lavoro del progetto, *VirtualTV*. Cambiarli toccherebbe tutti i file e i
collegamenti Android senza alcun vantaggio, quindi restano.

## Protocolli e norme

UPnP Device Architecture (SSDP, SOAP, GENA), UPnP AV MediaRenderer (AVTransport:1,
RenderingControl:1, ConnectionManager:1), DIDL-Lite, RFC 6455 (WebSocket), FIPS 180-4
(SHA-1). PintaTV aggiunge un'estensione facoltativa (`X_RemoteControl`) usata da altre app di
DonatellaTech per un controllo più completo; i trasmettitori comuni la ignorano.

*DLNA® è un marchio della Digital Living Network Alliance. PintaTV non è certificato DLNA; è
compatibile con dispositivi UPnP AV / DLNA.*

## Il nome

*Pinta* rende omaggio a *Chelonoidis abingdonii*, la tartaruga gigante dell'isola Pinta, nelle
Galápagos. L'ultimo individuo conosciuto, George il Solitario, è morto nel 2012. Il logo è una
tartaruga il cui guscio è uno schermo.

## Licenza

[MIT](LICENSE) — Copyright (c) 2026 Carlos N. Perez-Montenegro (DonatellaTech).
Librerie di terze parti: [THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md).

## Sostenere il progetto

Se PintaTV ti è utile, puoi [offrirmi un caffè](https://buymeacoffee.com/carlosnperezm).
È una donazione volontaria: non dà diritto ad assistenza, priorità o nuove funzioni, e non è
un pagamento né un abbonamento a un servizio.

Errori e suggerimenti: [issues](https://github.com/carlosperezco/PintaTV/issues) ·
contatto: contacto@donatellatech.com
