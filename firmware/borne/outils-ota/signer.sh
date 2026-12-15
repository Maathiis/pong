#!/usr/bin/env bash
# =============================================================================
#  signer.sh — Signe un firmware et prépare le manifeste de mise à jour
#  Usage (Git Bash, depuis firmware/borne/outils-ota) :
#      ./signer.sh ../build/esp32.esp32.esp32doit-devkit-v1/borne.ino.bin
#
#  La version est lue dans ../config.h (FW_VERSION) : on ne peut pas signer
#  sous un numéro différent de celui compilé dans le firmware.
#  Résultat dans ./a-publier/ : borne-<version>.bin et manifest.json
# =============================================================================
set -euo pipefail
cd "$(dirname "$0")"
BIN="${1:?Usage : ./signer.sh CHEMIN_DU_BIN (exporté par l IDE Arduino)}"
PRIVEE="${PONG_OTA_CLES:-$HOME/.pong-ota}/cle_privee.pem"
URL_BASE="${PONG_OTA_URL:-https://pong.164-132-199-27.sslip.io/firmware}"
CONFIG=../config.h

[ -f "$PRIVEE" ] || { echo "Clé privée introuvable ($PRIVEE) : lance d'abord ./cles.sh"; exit 1; }
[ -f "$BIN" ] || { echo "Fichier introuvable : $BIN"; exit 1; }
VERSION=$(sed -n 's/^#define FW_VERSION[[:space:]]*\([0-9][0-9]*\).*/\1/p' "$CONFIG")
[ -n "$VERSION" ] || { echo "FW_VERSION introuvable dans $CONFIG"; exit 1; }
if [ "$CONFIG" -nt "$BIN" ]; then
  echo "ATTENTION : config.h a été modifié APRÈS la compilation de $BIN."
  echo "Réexporte le binaire (Croquis > Exporter les binaires compilés) puis relance."
  exit 1
fi

TAILLE=$(wc -c < "$BIN" | tr -d ' ')
SHA=$(openssl dgst -sha256 -r "$BIN" | cut -d' ' -f1)
MESSAGE="pong-borne|$VERSION|$TAILLE|$SHA"          # exactement ce que vérifie ota.cpp
SIGNATURE=$(printf '%s' "$MESSAGE" | openssl dgst -sha256 -sign "$PRIVEE" | openssl base64 -A)

mkdir -p a-publier
cp "$BIN" "a-publier/borne-$VERSION.bin"
cat > a-publier/manifest.json <<JSON
{
  "version": $VERSION,
  "url": "$URL_BASE/borne-$VERSION.bin",
  "size": $TAILLE,
  "sha256": "$SHA",
  "signature": "$SIGNATURE"
}
JSON
echo "Version $VERSION signée ($TAILLE octets)."
echo "Fichiers prêts dans a-publier/ : borne-$VERSION.bin et manifest.json"
echo "Étape suivante : ./publier.sh"
