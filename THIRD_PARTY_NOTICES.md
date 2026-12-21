# Third-party notices

PintaTV's own code is MIT licensed ([LICENSE](LICENSE)). This repository distributes
**source code only**: no third-party code is included, and no binaries are published.

When you build PintaTV, it links dynamically, without modification, to these libraries
from your own system (MSYS2 or your Linux distribution). Their terms apply to the program
you build:

| Library | Used for | License | Source |
|---|---|---|---|
| GTK 3, GLib, Pango, Cairo, GDK-Pixbuf, HarfBuzz and their dependencies | Window and interface | Mostly LGPL 2.1+; some MIT/BSD-style (see each package) | https://gitlab.gnome.org/GNOME/gtk |
| libmpv | Media playback | LGPL 2.1+ or GPL 2+ depending on build options (the MSYS2 and most Linux builds are GPL) | https://github.com/mpv-player/mpv |
| FFmpeg (through libmpv) | Decoding audio and video | LGPL 2.1+ or GPL 2+ depending on build options | https://ffmpeg.org |

**Patents.** Some audio and video formats (for example H.264 or HEVC) may be covered by
patents in some countries. PintaTV contains no decoders: it uses those of your system.
Anyone who distributes binaries with decoders is responsible for the licences that apply
where they distribute them. This is not legal advice.

**Trademarks.** DLNA® is a trademark of the Digital Living Network Alliance. PintaTV is
not DLNA-certified; it is compatible with UPnP AV / DLNA devices.

**Specifications** (public documents, implemented from scratch): UPnP Device
Architecture; UPnP AV MediaRenderer, AVTransport:1, RenderingControl:1,
ConnectionManager:1; DIDL-Lite; IETF RFC 6455 (WebSocket); NIST FIPS 180-4 (SHA-1).

**Logo and icons:** original work for the project, MIT licensed.
