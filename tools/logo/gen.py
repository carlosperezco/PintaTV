"""Genera el logo (tortuga cuyo caparazón es una pantalla) en SVG y en VectorDrawable de Android.
Todas las formas son 'path' para poder reutilizarlas tal cual en Android.

Uso:  python3 gen.py <carpeta> [--cast]
  sin opción: PintaTV (pantalla azul)
  --cast:     PintaCast (pantalla roja)"""
import sys

def rrect(x, y, w, h, r):
    return (f"M{x+r},{y} H{x+w-r} A{r},{r} 0 0 1 {x+w},{y+r} V{y+h-r} A{r},{r} 0 0 1 {x+w-r},{y+h} "
            f"H{x+r} A{r},{r} 0 0 1 {x},{y+h-r} V{y+r} A{r},{r} 0 0 1 {x+r},{y} Z")

def ellipse(cx, cy, rx, ry):
    return (f"M{cx-rx},{cy} A{rx},{ry} 0 1 0 {cx+rx},{cy} A{rx},{ry} 0 1 0 {cx-rx},{cy} Z")

C = dict(body="#5BC48C", body_dark="#3FA572", shell="#1E7A5A", rim="#2A9A70", screen="#2F8CF0",
         glare="#58A6F5", play="#FFFFFF", eye="#101418", bg="#101418")
NAME = "PintaTV"
if "--cast" in sys.argv:
    # PintaCast: la misma tortuga con la pantalla roja.
    C.update(screen="#E5484D", glare="#F2777A")
    NAME = "PintaCast"

# Capas, de atrás hacia delante: (color, path)
shapes = [
    # cola
    ("body_dark", "M100,296 L52,322 Q44,328 54,330 L110,320 Z"),
    # patas (detrás del caparazón)
    ("body_dark", rrect(122, 290, 58, 86, 26)),
    ("body_dark", rrect(304, 290, 58, 86, 26)),
    # cuello
    ("body", "M350,246 C382,246 396,226 410,204 L448,228 C430,262 404,300 350,300 Z"),
    # cabeza
    ("body", ellipse(446, 206, 50, 43)),
    # caparazón = marco de la pantalla (cúpula)
    ("shell", "M100,306 V196 C100,132 150,92 214,92 H270 C334,92 384,132 384,196 V306 Z"),
    # pantalla
    ("screen", "M126,296 V202 C126,150 164,118 216,118 H268 C320,118 358,150 358,202 V296 Z"),
    # reflejo de la pantalla
    ("glare", "M126,202 C126,150 164,118 216,118 H250 L136,276 H126 Z"),
    # borde inferior del caparazón (más ancho, como el de una tortuga)
    ("rim", rrect(84, 290, 316, 34, 17)),
    # triángulo de reproducción (redondeado)
    ("play", "M214,166 C214,155 225,149 235,155 L297,193 C306,198 306,211 297,216 L235,254 C225,260 214,254 214,243 Z"),
    # ojo
    ("eye", ellipse(462, 195, 9, 10)),
    ("play", ellipse(465, 190, 3.5, 3.5)),
    # sonrisa
    ("eye", "M455,226 C462,233 474,233 481,224 L485,228 C476,241 459,241 451,230 Z"),
]

def svg(background, round_bg=False):
    out = ['<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 512 512" width="512" height="512">',
           f'<!-- Logo de {NAME} (DonatellaTech). Licencia MIT. -->']
    if background:
        if round_bg:
            out.append(f'<circle cx="256" cy="256" r="256" fill="{C["bg"]}"/>')
        else:
            out.append(f'<rect width="512" height="512" rx="112" fill="{C["bg"]}"/>')
        out.append('<g transform="translate(256 256) scale(0.86) translate(-270 -234)">')
    else:
        out.append('<g transform="translate(256 256) scale(1.02) translate(-270 -234)">')
    for col, d in shapes:
        out.append(f'<path fill="{C[col]}" d="{d}"/>')
    out.append('</g></svg>')
    return "\n".join(out) + "\n"

def vector():
    # Icono adaptativo: lienzo de 108 dp; contenido dentro del círculo seguro de 66 dp.
    s = 0.135
    cx, cy = 270, 234            # centro aproximado del dibujo
    tx, ty = 54 - cx * s, 54 - cy * s
    out = ['<?xml version="1.0" encoding="utf-8"?>',
           '<!-- Generado por tools/logo/gen.py: no editar a mano. -->',
           '<vector xmlns:android="http://schemas.android.com/apk/res/android"',
           '    android:width="108dp" android:height="108dp"',
           '    android:viewportWidth="108" android:viewportHeight="108">',
           f'    <group android:scaleX="{s}" android:scaleY="{s}" android:translateX="{tx:.3f}" android:translateY="{ty:.3f}">']
    for col, d in shapes:
        out.append(f'        <path android:fillColor="{C[col]}" android:pathData="{d}"/>')
    out += ['    </group>', '</vector>']
    return "\n".join(out) + "\n"

if __name__ == "__main__":
    d = sys.argv[1]
    open(f"{d}/logo.svg", "w").write(svg(False))
    open(f"{d}/icon.svg", "w").write(svg(True))
    open(f"{d}/icon_round.svg", "w").write(svg(True, True))
    open(f"{d}/ic_launcher_foreground.xml", "w").write(vector())
