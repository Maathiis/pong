#!/usr/bin/env bash
# =============================================================================
#  publier.sh — Envoie le firmware signé et son manifeste sur le VPS
#  Usage : ./publier.sh   (après ./signer.sh)
#  Les fichiers vont dans /srv/pong-firmware, servis en HTTPS sous /firmware/.
#  Le firmware est envoyé AVANT le manifeste : une borne ne voit jamais un
#  manifeste qui pointe vers un fichier pas encore arrivé.
# =============================================================================
set -euo pipefail
cd "$(dirname "$0")"
# Compte réservé à l'OTA : il n'écrit que dans /srv/pong-firmware (pas de sudo, pas d'accès au reste du VPS)
HOTE="${PONG_VPS:-pong-ota@vps-fbac818c.vps.ovh.net}"
[ -f a-publier/manifest.json ] || { echo "Rien à publier : lance d'abord ./signer.sh"; exit 1; }
VERSION=$(sed -n 's/.*"version": *\([0-9]*\).*/\1/p' a-publier/manifest.json)
BIN="a-publier/borne-$VERSION.bin"
scp "$BIN" "$HOTE:/srv/pong-firmware/"
scp a-publier/manifest.json "$HOTE:/srv/pong-firmware/manifest.json.tmp"
ssh "$HOTE" 'mv /srv/pong-firmware/manifest.json.tmp /srv/pong-firmware/manifest.json'
echo "Publié. Vérification :"
curl -s "https://pong.164-132-199-27.sslip.io/firmware/manifest.json" | head -c 300; echo
echo "Sur la borne : redémarrer, ou maintenir HAUT 4 s sur l'écran d'attente / le QR."
