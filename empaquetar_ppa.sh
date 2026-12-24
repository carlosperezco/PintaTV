#!/usr/bin/env bash
# =============================================================================
# Paquetes fuente para el PPA de Launchpad (ppa:osirisco/pinta). Sirve igual para
# PintaTV y PintaCast: el nombre del paquete se lee de debian/control.
#
#   ./empaquetar_ppa.sh                       paquetes fuente firmados para noble y resolute
#   ./empaquetar_ppa.sh --series "noble"      solo esas versiones de Ubuntu
#   ./empaquetar_ppa.sh --rev 2               segunda subida de la misma versión (…-0ppa2~…)
#   ./empaquetar_ppa.sh --probar              además compila el .deb aquí (sin firmar)
#   ./empaquetar_ppa.sh --subir               además sube los paquetes con dput
#   ./empaquetar_ppa.sh --sin-firma           no firma (solo para probar; Launchpad lo rechazaría)
#   ./empaquetar_ppa.sh --clave ID            firma con esa clave GPG (por defecto: la que tenga el
#                                             correo del Maintainer o, si no hay, su clave principal)
#   ./empaquetar_ppa.sh --destino NOMBRE      sección de ~/.dput.cf para subir (por defecto: ppa:osirisco/pinta)
#
# Requisitos (Debian/Ubuntu): git devscripts debhelper dput gnupg, y las dependencias de
# compilación de debian/control si se usa --probar.
#
# Launchpad compila los paquetes en sus servidores, sin internet: por eso el archivo .orig
# incluye el núcleo del submódulo external/PintaTV (en PintaCast). Se genera a partir del
# commit actual de git (HEAD), así que solo entra lo que está confirmado en git.
# =============================================================================
set -euo pipefail

SERIES="noble resolute"
REV=1
PROBAR=0
SUBIR=0
FIRMA=1
CLAVE="${DEBSIGN_KEYID:-}"
DESTINO="ppa:osirisco/pinta"
while (($#)); do
    case "$1" in
        --series)    SERIES="$2"; shift ;;
        --rev)       REV="$2"; shift ;;
        --probar)    PROBAR=1 ;;
        --subir)     SUBIR=1 ;;
        --sin-firma) FIRMA=0 ;;
        --clave)     CLAVE="$2"; shift ;;
        --destino)   DESTINO="$2"; shift ;;
        -h|--help)   sed -n 2,26p "$0"; exit 0 ;;
        *) echo "Opción desconocida: $1" >&2; exit 2 ;;
    esac
    shift
done

RAIZ="$(cd "$(dirname "$0")" && pwd)"
cd "$RAIZ"
for h in git debuild dpkg-source; do
    command -v "$h" >/dev/null || { echo "Falta '$h': sudo apt install git devscripts debhelper" >&2; exit 1; }
done
((SUBIR)) && ! command -v dput >/dev/null && { echo "Falta dput: sudo apt install dput" >&2; exit 1; }

PKG="$(sed -n 's/^Source: *//p' debian/control)"
VERSION="$(sed -n 's/^project([A-Za-z]* VERSION \([0-9.]*\).*/\1/p' CMakeLists.txt)"
[[ -n "$PKG" && -n "$VERSION" ]] || { echo "No se pudo leer el paquete o la versión" >&2; exit 1; }
MAINT="$(sed -n 's/^Maintainer: *//p' debian/control)"
echo "== $PKG $VERSION  (series: $SERIES, revisión ppa$REV)"

# Clave de firma: el Maintainer público (contacto@donatellatech.com) no tiene por qué coincidir
# con el correo de la clave registrada en Launchpad. Si no hay clave con ese correo, se usa la
# clave principal del usuario.
if ((FIRMA)) && [[ -z "$CLAVE" ]]; then
    CORREO="$(sed -n 's/.*<\(.*\)>.*/\1/p' <<<"$MAINT")"
    if ! gpg --list-secret-keys "$CORREO" >/dev/null 2>&1; then
        CLAVE="$(gpg --list-secret-keys --with-colons 2>/dev/null | awk -F: '$1=="sec"{print $5; exit}')"
        [[ -n "$CLAVE" ]] || { echo "No hay ninguna clave GPG privada en este equipo." >&2; exit 1; }
        echo "Firma con la clave $CLAVE ($(gpg --list-secret-keys --with-colons "$CLAVE" | awk -F: '$1=="uid"{print $10; exit}'))"
    fi
fi

if [[ -n "$(git status --porcelain -- . ':(exclude)ppa')" ]]; then
    echo "Aviso: hay cambios sin confirmar en git; el paquete usa el último commit (HEAD)." >&2
fi
if [[ -f .gitmodules ]] && git submodule status | grep -q '^-'; then
    echo "Falta el submódulo: git submodule update --init" >&2; exit 1
fi

SALIDA="$RAIZ/ppa"
mkdir -p "$SALIDA"
ORIG="$SALIDA/${PKG}_${VERSION}.orig.tar.gz"

# --- 1. Archivo .orig (una vez por versión: Launchpad exige que no cambie) ----
if [[ -f "$ORIG" ]]; then
    echo "Se reutiliza $(basename "$ORIG") (ya existe; no debe cambiar entre subidas)."
else
    TMP="$(mktemp -d)"
    DIR="$TMP/$PKG-$VERSION"
    mkdir -p "$DIR"
    git archive --format=tar HEAD -- . ':(exclude)debian' ':(exclude)ppa' | tar -x -C "$DIR"
    if [[ -f .gitmodules ]]; then
        git submodule foreach --quiet --recursive \
            'mkdir -p "'"$DIR"'/$sm_path" && git archive --format=tar HEAD | tar -x -C "'"$DIR"'/$sm_path"'
    fi
    FECHA="$(git log -1 --format=%ct)"
    tar --sort=name --mtime="@$FECHA" --owner=0 --group=0 --numeric-owner \
        -C "$TMP" -cf - "$PKG-$VERSION" | gzip -n -9 > "$ORIG"
    rm -rf "$TMP"
    echo "Creado $(basename "$ORIG")"
fi

# --- 2. Un paquete fuente por versión de Ubuntu -----------------------------
PRIMERO=1
CHANGES=()
for S in $SERIES; do
    V="${VERSION}-0ppa${REV}~${S}1"
    W="$SALIDA/trabajo-$S"
    rm -rf "$W" && mkdir -p "$W"
    tar -xzf "$ORIG" -C "$W"
    cp -r debian "$W/$PKG-$VERSION/"
    chmod +x "$W/$PKG-$VERSION/debian/rules"
    cp "$ORIG" "$W/"
    # Primera línea del changelog: versión y serie de esta subida
    sed -i "1s/^.*\$/$PKG ($V) $S; urgency=medium/" "$W/$PKG-$VERSION/debian/changelog"
    sed -i "0,/^ -- .*/s// -- $MAINT  $(date -R)/" "$W/$PKG-$VERSION/debian/changelog"

    OPC=(-S -d)
    ((PRIMERO)) && OPC+=(-sa) || OPC+=(-sd)
    ((FIRMA)) || OPC+=(-us -uc)
    [[ -n "$CLAVE" ]] && ((FIRMA)) && OPC+=("-k$CLAVE")
    echo "-- $V"
    (cd "$W/$PKG-$VERSION" && debuild "${OPC[@]}")
    cp "$W"/*.dsc "$W"/*.debian.tar.* "$W"/*_source.* "$SALIDA/" 2>/dev/null || true
    CHANGES+=("$SALIDA/${PKG}_${V}_source.changes")

    if ((PROBAR && PRIMERO)); then
        echo "-- Compilación de prueba del .deb ($S)"
        (cd "$W/$PKG-$VERSION" && dpkg-buildpackage -us -uc -b)
        cp "$W"/*.deb "$SALIDA/"
        command -v lintian >/dev/null && lintian "$SALIDA"/*.deb || true
    fi
    PRIMERO=0
done

echo
echo "Paquetes fuente en: $SALIDA"
printf '   %s\n' "${CHANGES[@]##*/}"

# --- 3. Subida ---------------------------------------------------------------
if ((SUBIR)); then
    ((FIRMA)) || { echo "No se sube sin firma." >&2; exit 1; }
    for c in "${CHANGES[@]}"; do dput "$DESTINO" "$c"; done
    echo "Subido. Launchpad avisa por correo y compila en unos minutos: https://launchpad.net/~osirisco/+archive/ubuntu/pinta/+packages"
else
    echo "Para subirlos: dput $DESTINO <archivo>_source.changes   (o vuelva a ejecutar con --subir)"
fi
