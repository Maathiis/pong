#!/usr/bin/env bash
# =============================================================================
#  cles.sh — Crée la paire de clés de signature des mises à jour (UNE SEULE FOIS)
#  À lancer dans Git Bash (Windows) ou un terminal (macOS/Linux) : ./cles.sh
#
#  - clé PRIVÉE : ~/.pong-ota/cle_privee.pem. Elle signe les mises à jour.
#    Ne JAMAIS la mettre dans Git, ni l'envoyer. Si elle est perdue, il faudra
#    reflasher la borne en USB avec une nouvelle clé publique.
#  - clé PUBLIQUE : affichée à la fin, à coller dans config.h (OTA_CLE_PUBLIQUE).
#    Elle ne sert qu'à vérifier : elle peut être dans Git.
# =============================================================================
set -euo pipefail
DOSSIER="${PONG_OTA_CLES:-$HOME/.pong-ota}"
PRIVEE="$DOSSIER/cle_privee.pem"
mkdir -p "$DOSSIER"
chmod 700 "$DOSSIER" 2>/dev/null || true
if [ -f "$PRIVEE" ]; then
  echo "Une clé existe déjà : $PRIVEE (on la garde)."
else
  # ECDSA sur la courbe P-256 (prime256v1), vérifiable par mbedTLS sur l'ESP32
  openssl ecparam -name prime256v1 -genkey -noout -out "$PRIVEE"
  chmod 600 "$PRIVEE" 2>/dev/null || true
  echo "Clé privée créée : $PRIVEE"
fi
echo
echo "Clé PUBLIQUE à coller dans config.h, entre R\"PEM( et )PEM\" :"
echo
openssl ec -in "$PRIVEE" -pubout 2>/dev/null
