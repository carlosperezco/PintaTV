#!/usr/bin/env python3
"""
Prueba de protocolos del receptor (solo biblioteca estándar de Python 3).

  1. Descubrimiento SSDP (M-SEARCH)
  2. Descripción del dispositivo y de los servicios
  3. Acciones SOAP (AVTransport, RenderingControl, ConnectionManager)
  4. Eventos GENA (SUBSCRIBE + NOTIFY recibido)
  5. Control web por WebSocket

Uso:
  python3 tools/test_dlna.py                 # descubre el receptor en la red
  python3 tools/test_dlna.py --url http://127.0.0.1:39520/dlna/device.xml
  python3 tools/test_dlna.py --media https://ejemplo/video.mp4
"""
import argparse
import base64
import http.server
import json
import os
import re
import socket
import struct
import sys
import threading
import time
import urllib.request
import xml.etree.ElementTree as ET

AVT = "urn:schemas-upnp-org:service:AVTransport:1"
RC = "urn:schemas-upnp-org:service:RenderingControl:1"
CM = "urn:schemas-upnp-org:service:ConnectionManager:1"
DEFAULT_MEDIA = "http://example.com/video.mp4"

ok_count = 0
fail_count = 0


def check(cond, what):
    global ok_count, fail_count
    if cond:
        ok_count += 1
        print("  OK   " + what)
    else:
        fail_count += 1
        print("  FAIL " + what)


def discover(timeout=3.0):
    msg = ("M-SEARCH * HTTP/1.1\r\nHOST: 239.255.255.250:1900\r\nMAN: \"ssdp:discover\"\r\n"
           "MX: 1\r\nST: urn:schemas-upnp-org:device:MediaRenderer:1\r\n\r\n").encode()
    s = socket.socket(socket.AF_INET, socket.SOCK_DGRAM, socket.IPPROTO_UDP)
    s.setsockopt(socket.IPPROTO_IP, socket.IP_MULTICAST_TTL, 2)
    s.settimeout(0.5)
    s.sendto(msg, ("239.255.255.250", 1900))
    found = {}
    end = time.time() + timeout
    while time.time() < end:
        try:
            data, addr = s.recvfrom(4096)
        except socket.timeout:
            continue
        text = data.decode(errors="replace")
        loc = re.search(r"(?im)^LOCATION:\s*(\S+)", text)
        usn = re.search(r"(?im)^USN:\s*(\S+)", text)
        if loc:
            found[loc.group(1)] = usn.group(1) if usn else ""
    return found


def soap(control_url, service, action, args):
    body = ('<?xml version="1.0" encoding="utf-8"?><s:Envelope xmlns:s="http://schemas.xmlsoap.org/soap/envelope/" '
            's:encodingStyle="http://schemas.xmlsoap.org/soap/encoding/"><s:Body><u:%s xmlns:u="%s">%s</u:%s>'
            '</s:Body></s:Envelope>') % (action, service,
                                         "".join("<%s>%s</%s>" % (k, xml_escape(v), k) for k, v in args), action)
    req = urllib.request.Request(control_url, data=body.encode(), method="POST", headers={
        "Content-Type": 'text/xml; charset="utf-8"', "SOAPACTION": '"%s#%s"' % (service, action)})
    try:
        with urllib.request.urlopen(req, timeout=5) as r:
            return r.status, parse_soap(r.read())
    except urllib.error.HTTPError as e:
        return e.code, parse_soap(e.read())


def xml_escape(s):
    return (str(s).replace("&", "&amp;").replace("<", "&lt;").replace(">", "&gt;")
            .replace('"', "&quot;"))


def parse_soap(data):
    out = {}
    try:
        root = ET.fromstring(data)
    except ET.ParseError:
        return out
    for el in root.iter():
        tag = el.tag.split("}")[-1]
        if len(el) == 0:
            out[tag] = el.text or ""
    return out


class NotifyHandler(http.server.BaseHTTPRequestHandler):
    events = []

    def do_NOTIFY(self):
        n = int(self.headers.get("Content-Length", "0"))
        body = self.rfile.read(n).decode(errors="replace")
        NotifyHandler.events.append((self.headers.get("SID"), self.headers.get("SEQ"), body))
        self.send_response(200)
        self.end_headers()

    def log_message(self, *a):
        pass


def ws_connect(host, port, path="/ws"):
    s = socket.create_connection((host, port), timeout=5)
    key = base64.b64encode(os.urandom(16)).decode()
    s.sendall(("GET %s HTTP/1.1\r\nHost: %s:%d\r\nUpgrade: websocket\r\nConnection: Upgrade\r\n"
               "Sec-WebSocket-Key: %s\r\nSec-WebSocket-Version: 13\r\n\r\n" % (path, host, port, key)).encode())
    resp = b""
    while b"\r\n\r\n" not in resp:
        resp += s.recv(1024)
    head, rest = resp.split(b"\r\n\r\n", 1)
    return s, head.decode(), rest


def ws_send(s, text):
    data = text.encode()
    mask = os.urandom(4)
    hdr = bytes([0x81])
    n = len(data)
    if n < 126:
        hdr += bytes([0x80 | n])
    elif n < 65536:
        hdr += bytes([0x80 | 126]) + struct.pack(">H", n)
    else:
        hdr += bytes([0x80 | 127]) + struct.pack(">Q", n)
    s.sendall(hdr + mask + bytes(b ^ mask[i % 4] for i, b in enumerate(data)))


def ws_recv(s, buf):
    def need(k):
        nonlocal buf
        while len(buf) < k:
            chunk = s.recv(4096)
            if not chunk:
                raise ConnectionError("cerrado")
            buf += chunk
    need(2)
    n = buf[1] & 0x7F
    pos = 2
    if n == 126:
        need(4)
        n = struct.unpack(">H", buf[2:4])[0]
        pos = 4
    elif n == 127:
        need(10)
        n = struct.unpack(">Q", buf[2:10])[0]
        pos = 10
    need(pos + n)
    payload = buf[pos:pos + n]
    return payload.decode(errors="replace"), buf[pos + n:]


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--url", help="URL de device.xml (si no, se descubre por SSDP)")
    ap.add_argument("--media", default=DEFAULT_MEDIA, help="URL de un vídeo para probar")
    ap.add_argument("--no-ws", action="store_true", help="No probar el control web")
    a = ap.parse_args()

    print("1. Descubrimiento SSDP")
    location = a.url
    found = discover()
    for loc, usn in found.items():
        print("     " + loc + "  " + usn)
    if not location:
        check(len(found) > 0, "se encontró al menos un Media Renderer")
        if not found:
            return 1
        location = next(iter(found))
    else:
        check(any(loc.split("/dlna")[0].split(":")[-1] == location.split("/dlna")[0].split(":")[-1]
                  for loc in found), "el receptor responde a M-SEARCH")

    base = re.match(r"(https?://[^/]+)", location).group(1)
    host, port = base[7:].split(":")
    port = int(port)

    print("2. Descripción")
    with urllib.request.urlopen(location, timeout=5) as r:
        desc = r.read()
    root = ET.fromstring(desc)
    ns = {"d": "urn:schemas-upnp-org:device-1-0"}
    name = root.find(".//d:friendlyName", ns).text
    check(bool(name), "friendlyName = " + str(name))
    services = {s.find("d:serviceType", ns).text: s for s in root.findall(".//d:service", ns)}
    check(set(services) == {AVT, RC, CM}, "tres servicios declarados")
    for st, s in services.items():
        with urllib.request.urlopen(base + s.find("d:SCPDURL", ns).text, timeout=5) as r:
            ET.fromstring(r.read())
        check(True, "SCPD válido: " + st.split(":")[-2])
    ctl = {st: base + s.find("d:controlURL", ns).text for st, s in services.items()}
    evt = {st: base + s.find("d:eventSubURL", ns).text for st, s in services.items()}

    print("3. SOAP")
    code, r = soap(ctl[CM], CM, "GetProtocolInfo", [])
    check(code == 200 and "video/mp4" in r.get("Sink", ""), "GetProtocolInfo")

    # Servidor para recibir eventos
    srv = http.server.HTTPServer(("0.0.0.0", 0), NotifyHandler)
    threading.Thread(target=srv.serve_forever, daemon=True).start()
    probe = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    probe.connect((host, port))
    my_ip = probe.getsockname()[0]
    probe.close()
    cb = "<http://%s:%d/evt>" % (my_ip, srv.server_port)
    req = urllib.request.Request(evt[AVT], method="SUBSCRIBE",
                                 headers={"CALLBACK": cb, "NT": "upnp:event", "TIMEOUT": "Second-300"})
    with urllib.request.urlopen(req, timeout=5) as resp:
        sid = resp.headers.get("SID")
    check(bool(sid), "SUBSCRIBE AVTransport -> " + str(sid))

    didl = ('<DIDL-Lite xmlns="urn:schemas-upnp-org:metadata-1-0/DIDL-Lite/" '
            'xmlns:dc="http://purl.org/dc/elements/1.1/" xmlns:upnp="urn:schemas-upnp-org:metadata-1-0/upnp/">'
            '<item id="1" parentID="0" restricted="1"><dc:title>Prueba &amp; demo</dc:title>'
            '<upnp:class>object.item.videoItem</upnp:class>'
            '<res protocolInfo="http-get:*:video/mp4:*">%s</res></item></DIDL-Lite>') % xml_escape(a.media)
    code, _ = soap(ctl[AVT], AVT, "SetAVTransportURI",
                   [("InstanceID", 0), ("CurrentURI", a.media), ("CurrentURIMetaData", didl)])
    check(code == 200, "SetAVTransportURI")
    code, _ = soap(ctl[AVT], AVT, "Play", [("InstanceID", 0), ("Speed", "1")])
    check(code == 200, "Play")
    time.sleep(2.5)
    code, r = soap(ctl[AVT], AVT, "GetTransportInfo", [("InstanceID", 0)])
    check(code == 200 and r.get("CurrentTransportState") in ("PLAYING", "TRANSITIONING"),
          "GetTransportInfo = " + r.get("CurrentTransportState", "?"))
    code, r = soap(ctl[AVT], AVT, "GetPositionInfo", [("InstanceID", 0)])
    check(code == 200 and r.get("TrackURI") == a.media, "GetPositionInfo RelTime=%s Dur=%s" %
          (r.get("RelTime"), r.get("TrackDuration")))
    code, r = soap(ctl[AVT], AVT, "GetMediaInfo", [("InstanceID", 0)])
    check(code == 200 and "Prueba &amp; demo" in r.get("CurrentURIMetaData", "").replace("&amp;amp;", "&amp;"),
          "GetMediaInfo conserva el DIDL")
    code, _ = soap(ctl[AVT], AVT, "Seek", [("InstanceID", 0), ("Unit", "REL_TIME"), ("Target", "0:00:10")])
    check(code == 200, "Seek 0:00:10")
    code, _ = soap(ctl[AVT], AVT, "Seek", [("InstanceID", 0), ("Unit", "REL_TIME"), ("Target", "abc")])
    check(code == 500, "Seek no válido -> error 711")
    code, _ = soap(ctl[AVT], AVT, "Pause", [("InstanceID", 0)])
    check(code == 200, "Pause")
    time.sleep(0.6)
    code, r = soap(ctl[AVT], AVT, "GetTransportInfo", [("InstanceID", 0)])
    check(r.get("CurrentTransportState") == "PAUSED_PLAYBACK", "estado PAUSED_PLAYBACK")
    code, _ = soap(ctl[RC], RC, "SetVolume", [("InstanceID", 0), ("Channel", "Master"), ("DesiredVolume", 35)])
    check(code == 200, "SetVolume 35")
    time.sleep(0.3)
    code, r = soap(ctl[RC], RC, "GetVolume", [("InstanceID", 0), ("Channel", "Master")])
    check(r.get("CurrentVolume") == "35", "GetVolume = " + r.get("CurrentVolume", "?"))
    code, _ = soap(ctl[AVT], AVT, "NoExiste", [("InstanceID", 0)])
    check(code == 500, "acción desconocida -> error 401")
    code, _ = soap(ctl[AVT], AVT, "SetAVTransportURI", [("InstanceID", 0), ("CurrentURI", "file:///etc/passwd"),
                                                        ("CurrentURIMetaData", "")])
    check(code == 500, "URI file:// rechazada")

    print("4. Eventos GENA")
    time.sleep(1.0)
    evs = NotifyHandler.events
    check(len(evs) >= 2, "NOTIFY recibidos: %d" % len(evs))
    if evs:
        check(evs[0][1] == "0" and "TransportState" in evs[0][2], "evento inicial (SEQ 0) completo")
        check(any("PAUSED_PLAYBACK" in e[2] for e in evs), "evento con PAUSED_PLAYBACK")
    req = urllib.request.Request(evt[AVT], method="UNSUBSCRIBE", headers={"SID": sid})
    with urllib.request.urlopen(req, timeout=5) as resp:
        check(resp.status == 200, "UNSUBSCRIBE")

    if not a.no_ws:
        print("5. Control web (WebSocket)")
        with urllib.request.urlopen(base + "/", timeout=5) as r:
            check(b"WebSocket" in r.read(), "página del control web")
        s, head, buf = ws_connect(host, port)
        check(" 101 " in head.split("\r\n")[0], "handshake WebSocket")
        msg, buf = ws_recv(s, buf)
        st = json.loads(msg)
        check(st.get("type") == "status", "estado inicial: " + st.get("state", "?"))
        ws_send(s, json.dumps({"cmd": "toggle"}))
        deadline = time.time() + 3
        state = None
        while time.time() < deadline:
            msg, buf = ws_recv(s, buf)
            st = json.loads(msg)
            if st.get("type") == "status":
                state = st.get("state")
                if state == "playing":
                    break
        check(state == "playing", "toggle -> playing")
        ws_send(s, json.dumps({"cmd": "load", "url": "javascript:alert(1)"}))
        msg, buf = ws_recv(s, buf)
        while json.loads(msg).get("type") != "error":
            msg, buf = ws_recv(s, buf)
        check(json.loads(msg).get("code") == "invalid_url", "URL no válida rechazada")
        ws_send(s, json.dumps({"cmd": "stop"}))
        time.sleep(0.5)
        s.close()

    code, _ = soap(ctl[AVT], AVT, "Stop", [("InstanceID", 0)])
    check(code == 200, "Stop")
    print("\nResultado: %d correctas, %d fallidas" % (ok_count, fail_count))
    srv.shutdown()
    return 0 if fail_count == 0 else 1


if __name__ == "__main__":
    sys.exit(main())
