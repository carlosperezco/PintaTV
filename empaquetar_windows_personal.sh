#!/usr/bin/env bash
# =============================================================================
# PintaTV — instalador para USO PERSONAL en Windows (MSYS2, terminal UCRT64)
#
#   ./empaquetar_windows_personal.sh     crea dist-personal/ e
#                                        instalador/PintaTV-X.Y.Z-win64-uso-personal.exe
#
# NO ES PARA DISTRIBUIR. PintaTV incluye aquí libmpv y FFmpeg de MSYS2, compilados con
# opciones GPL, y decodificadores que pueden estar sujetos a patentes según el país. Por eso
# el proyecto publica solo el código fuente. Este instalador sirve para que quien compila
# PintaTV lo instale en SU PROPIO equipo y lo abra sin MSYS2. Si se entregara a otras
# personas, habría que cumplir la GPL (ofrecer todo el código fuente) y revisar las patentes.
#
# Estructura (la que espera GTK para encontrar sus recursos):
#   bin/pintatv.exe + DLL (GTK, mpv, FFmpeg…)
#   lib/gdk-pixbuf-2.0/2.10.0/loaders/ + loaders.cache
#   share/glib-2.0/schemas, share/icons/{Adwaita,hicolor}
#   share/pintatv/{config,lang,assets,web}
#   etc/fonts            (configuración de fuentes para los subtítulos de mpv)
#   licenses/            licencias de cada paquete + LISTA.md
#   NO_DISTRIBUIR.txt, LICENSE, THIRD_PARTY_NOTICES.md
# =============================================================================
set -euo pipefail

[[ "${MSYSTEM:-}" == "UCRT64" ]] || { echo "Ejecute este script en la terminal 'MSYS2 UCRT64'." >&2; exit 1; }

faltan=()
command -v objdump  >/dev/null || faltan+=(mingw-w64-ucrt-x86_64-binutils)
command -v makensis >/dev/null || faltan+=(mingw-w64-ucrt-x86_64-nsis)
if ((${#faltan[@]})); then
    echo "Faltan herramientas. Instálelas con:" >&2
    echo "  pacman -S --needed ${faltan[*]}" >&2
    exit 1
fi

RAIZ="$(cd "$(dirname "$0")" && pwd)"
cd "$RAIZ"
P="$MINGW_PREFIX"                      # /ucrt64
VERSION="$(sed -n 's/^project(PintaTV VERSION \([0-9.]*\).*/\1/p' CMakeLists.txt)"
[[ -n "$VERSION" ]] || { echo "No se encontró la versión en CMakeLists.txt" >&2; exit 1; }
echo "== PintaTV $VERSION (uso personal, no para distribuir)"
D=dist-personal

# --- 1. Compilar en limpio ---------------------------------------------------
rm -rf build-dist
cmake -S . -B build-dist -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build-dist
EXE=build-dist/pintatv.exe
[[ -f "$EXE" ]] || { echo "No se generó $EXE" >&2; exit 1; }

# --- 2. Estructura -----------------------------------------------------------
rm -rf "$D"
mkdir -p "$D/bin" "$D/share/pintatv" "$D/licenses"
cp "$EXE" "$D/bin/"
strip "$D/bin/pintatv.exe"
cp -r config lang assets "$D/share/pintatv/"
cp -r core/web "$D/share/pintatv/web"
cp LICENSE THIRD_PARTY_NOTICES.md "$D/"

PIX="lib/gdk-pixbuf-2.0/2.10.0"
mkdir -p "$D/$PIX/loaders"
cp "$P/$PIX/loaders/"*.dll "$D/$PIX/loaders/" 2>/dev/null || true
mkdir -p "$D/share/glib-2.0/schemas"
cp "$P/share/glib-2.0/schemas/"*.xml "$D/share/glib-2.0/schemas/" 2>/dev/null || true
glib-compile-schemas "$D/share/glib-2.0/schemas"
mkdir -p "$D/share/icons/hicolor"
cp -r "$P/share/icons/Adwaita" "$D/share/icons/"
cp "$P/share/icons/hicolor/index.theme" "$D/share/icons/hicolor/"
gtk-update-icon-cache -q -f "$D/share/icons/Adwaita" 2>/dev/null || true
if [[ -d "$P/etc/fonts" ]]; then mkdir -p "$D/etc" && cp -r "$P/etc/fonts" "$D/etc/"; fi

# --- 3. DLL necesarias (tablas de importación con objdump, de forma recursiva) --
declare -A EN_PREFIJO=()
for f in "$P"/bin/*.dll; do EN_PREFIJO["$(basename "${f,,}")"]="$f"; done
declare -A DLLS=()
pendientes=("$D/bin/pintatv.exe" "$D/$PIX/loaders/"*.dll)
while ((${#pendientes[@]})); do
    f="${pendientes[0]}"; pendientes=("${pendientes[@]:1}")
    [[ -f "$f" ]] || continue
    while read -r nombre; do
        dll="${EN_PREFIJO[${nombre,,}]:-}"
        [[ -n "$dll" && -z "${DLLS[$dll]:-}" ]] || continue
        DLLS[$dll]=1
        cp "$dll" "$D/bin/"
        pendientes+=("$dll")
    done < <(objdump -p "$f" | awk '/DLL Name:/ { print $3 }' | tr -d '\r')
done
((${#DLLS[@]})) || { echo "No se encontró ninguna DLL." >&2; exit 1; }
echo "DLL copiadas: ${#DLLS[@]}"

(cd "$D" && "$P/bin/gdk-pixbuf-query-loaders.exe" "$PIX"/loaders/*.dll \
    | sed "s|$(cygpath -m "$RAIZ/$D")/||g; s|$RAIZ/$D/||g" > "$PIX/loaders.cache")

# --- 4. Licencias (aunque no se distribuya, queda todo documentado) ----------
LISTA="$D/licenses/LISTA.md"
{
    echo "# Bibliotecas incluidas en PintaTV $VERSION — copia de USO PERSONAL"
    echo
    echo "Generado el $(date +%Y-%m-%d). **No es para distribuir** (ver NO_DISTRIBUIR.txt)."
    echo "Todas se usan sin modificar, enlazadas dinámicamente."
    echo
    echo "| Paquete | Versión | Licencia | Proyecto | Código fuente | DLL |"
    echo "|---|---|---|---|---|---|"
} > "$LISTA"
declare -A PAQ_DLL=()
for f in "${!DLLS[@]}" "$P/$PIX/loaders/"*.dll "$P/share/icons/Adwaita/index.theme"; do
    [[ -f "$f" ]] || continue
    pkg="$(pacman -Qqo "$f" 2>/dev/null || echo '?')"
    PAQ_DLL[$pkg]+="$(basename "$f") "
done
for pkg in $(printf '%s\n' "${!PAQ_DLL[@]}" | sort); do
    if [[ "$pkg" == "?" ]]; then
        echo "| (sin paquete) | | | | | ${PAQ_DLL[$pkg]} |" >> "$LISTA"; continue
    fi
    ver="$(pacman -Q "$pkg" | awk '{print $2}')"
    lic="$(pacman -Qi "$pkg" | sed -n 's/^Licenses *: *//p')"
    url="$(pacman -Qi "$pkg" | sed -n 's/^URL *: *//p')"
    base="$(awk '/^%BASE%/{getline; print; exit}' "/var/lib/pacman/local/$pkg-$ver/desc" 2>/dev/null || true)"
    [[ -n "$base" ]] || base="$pkg"
    corto="${pkg#mingw-w64-ucrt-x86_64-}"
    [[ -d "$P/share/licenses/$corto" ]] && cp -r "$P/share/licenses/$corto" "$D/licenses/$corto"
    echo "| $corto | $ver | $lic | $url | https://repo.msys2.org/mingw/sources/$base-$ver.src.tar.zst | ${PAQ_DLL[$pkg]} |" >> "$LISTA"
done

cat > "$D/NO_DISTRIBUIR.txt" <<EOF
PintaTV $VERSION — copia de USO PERSONAL / PERSONAL USE ONLY / SOLO USO PERSONALE

ES  Esta copia se compiló para instalarla en el propio equipo de quien la compiló.
    No es una versión publicada de PintaTV y no debe entregarse a otras personas.
    Incluye libmpv y FFmpeg con licencia GPL y decodificadores que pueden estar sujetos a
    patentes según el país. PintaTV se distribuye solo como código fuente:
    https://github.com/carlosperezco/PintaTV

EN  This copy was built to be installed on the builder's own computer. It is not a
    published release of PintaTV and must not be given to other people. It includes
    GPL-licensed libmpv and FFmpeg, and decoders that may be subject to patents depending
    on the country. PintaTV is distributed as source code only:
    https://github.com/carlosperezco/PintaTV

IT  Questa copia è stata compilata per essere installata sul computer di chi l'ha
    compilata. Non è una versione pubblicata di PintaTV e non deve essere data ad altre
    persone. Include libmpv e FFmpeg con licenza GPL e decodificatori che possono essere
    soggetti a brevetti a seconda del paese. PintaTV è distribuito solo come codice sorgente:
    https://github.com/carlosperezco/PintaTV

Licencias / Licenses / Licenze: licenses/LISTA.md
EOF

# --- 5. Instalador -----------------------------------------------------------
mkdir -p instalador
OUT="instalador/PintaTV-$VERSION-win64-uso-personal.exe"
makensis -V2 -DVERSION="$VERSION" -DDIST="$(cygpath -w "$RAIZ/$D")" \
    -DOUTFILE="$(cygpath -w "$RAIZ/$OUT")" -DROOT="$(cygpath -w "$RAIZ")" \
    packaging/windows/pintatv-personal.nsi
echo "Listo: $OUT"
echo "Recuerde: es solo para su equipo. No lo suba a GitHub ni lo comparta."
