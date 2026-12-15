#!/usr/bin/env bash
# Installe ou met à jour Pong sur le VPS. À lancer EN ROOT dans /srv/pong (deploy/push.sh le fait depuis le Mac) :
#   sudo /srv/pong/deploy/install.sh
# Relançable sans risque : ce qui existe déjà (secrets, comptes MQTT, certificat) est gardé.
set -euo pipefail
cd "$(dirname "$0")/.."

DOMAIN="${PONG_DOMAIN:-pong.164-132-199-27.sslip.io}"
COMPOSE="docker compose -f docker-compose.prod.yml"
SECRETS=deploy/mosquitto/secrets
step() { printf '\n\033[1;35m▶ %s\033[0m\n' "$*"; }

[ "$(id -u)" = 0 ] || { echo "À lancer avec sudo." >&2; exit 1; }
chmod +x deploy/*.sh
# La copie depuis le Mac peut arriver en 600 : Mosquitto (utilisateur 1883 dans le conteneur) doit lire sa config.
chmod 755 . deploy deploy/mosquitto
chmod 644 deploy/mosquitto/mosquitto.conf deploy/mosquitto/acl deploy/pong.caddy docker-compose.prod.yml

step "Secrets (.env)"
if [ ! -f .env ]; then
  cat > .env <<EOF
POSTGRES_PASSWORD=$(openssl rand -hex 32)
MQTT_API_PASSWORD=$(openssl rand -hex 32)
JWT_SECRET=$(openssl rand -hex 32)
TARGET_SCORE=7
EOF
  chmod 600 .env
  echo "Créé."
else
  echo "Déjà là, gardé."
fi

step "Caddy : publication de https://$DOMAIN"
CADDY="${CADDY_CONTAINER:-proxy-caddy-1}"   # Caddy commun du VPS (/srv/proxy)
SITES="$(docker inspect "$CADDY" --format '{{range .Mounts}}{{if eq .Destination "/etc/caddy/sites"}}{{.Source}}{{end}}{{end}}')"
[ -d "$SITES" ] || { echo "Dossier sites/ de Caddy introuvable." >&2; exit 1; }
sed "s/^pong\.[^ ]* {/$DOMAIN {/" deploy/pong.caddy > "$SITES/pong.caddy"
docker exec "$CADDY" caddy reload --config /etc/caddy/Caddyfile
curl -s -o /dev/null --max-time 20 "https://$DOMAIN" || true   # déclenche la demande de certificat

step "Dossier du firmware (OTA)"
# Compte qui dépose les mises à jour de la borne : sans sudo ni docker, il n'écrit que dans /srv/pong-firmware.
id pong-ota >/dev/null 2>&1 || useradd --create-home --shell /bin/bash pong-ota
install -d -o pong-ota -g pong-ota -m 755 /srv/pong-firmware
echo "OK (clés SSH autorisées : /home/pong-ota/.ssh/authorized_keys)."

step "Comptes MQTT"
mkdir -p "$SECRETS"
has_user() { [ -f "$SECRETS/passwd" ] && grep -q "^$1:" "$SECRETS/passwd"; }
if ! has_user pong-api; then
  ./deploy/mqtt-user.sh pong-api "$(grep '^MQTT_API_PASSWORD=' .env | cut -d= -f2)" >/dev/null
  echo "Compte pong-api créé."
fi
if ! has_user borne-01; then
  PASS="$(openssl rand -hex 16)"
  ./deploy/mqtt-user.sh borne-01 "$PASS" >/dev/null
  echo "borne-01 $PASS" >> "$SECRETS/comptes-bornes.txt"
  chmod 600 "$SECRETS/comptes-bornes.txt"
  echo "Compte borne-01 créé."
fi

step "Certificat TLS pour Mosquitto"
for i in $(seq 1 30); do
  if ./deploy/sync-mqtt-cert.sh 2>/dev/null; then break; fi
  [ "$i" = 30 ] && { echo "Caddy n'a pas encore le certificat : voir docker logs $CADDY" >&2; exit 1; }
  sleep 4
done
# Droits d'accès MQTT : copiés à côté des mots de passe, lisibles par Mosquitto seul.
install -o 1883 -g 1883 -m 600 deploy/mosquitto/acl "$SECRETS/acl"
chown -R 1883:1883 "$SECRETS"
chmod 700 "$SECRETS"

step "Pare-feu"
if command -v ufw >/dev/null && ufw status | grep -q "Status: active"; then
  ufw allow 8883/tcp >/dev/null && echo "Port 8883 ouvert."
else
  echo "ufw inactif, rien à faire."
fi

step "Sauvegarde de la base avant la mise à jour"
./deploy/sauvegarde.sh avant-deploiement

step "Lancement (build de l'API)"
$COMPOSE up -d --build
$COMPOSE restart mqtt   # relit la config, les comptes et les droits à chaque déploiement

step "Renouvellement automatique du certificat (cron)"
( crontab -l 2>/dev/null | grep -v sync-mqtt-cert || true
  echo "17 4 * * 1 $(pwd)/deploy/sync-mqtt-cert.sh >> /var/log/pong-cert.log 2>&1" ) | crontab -
echo "OK."

step "Sauvegarde quotidienne de la base (cron, conservation 30 jours)"
( crontab -l 2>/dev/null | grep -v pong/deploy/sauvegarde || true
  echo "40 3 * * * $(pwd)/deploy/sauvegarde.sh >> /var/log/pong-sauvegarde.log 2>&1" ) | crontab -
echo "OK."

step "Vérification"
for i in $(seq 1 30); do
  if curl -fs --max-time 5 "https://$DOMAIN/api/health" >/dev/null; then
    echo "API en ligne : https://$DOMAIN/api"
    break
  fi
  [ "$i" = 30 ] && { echo "L'API ne répond pas : $COMPOSE logs api" >&2; exit 1; }
  sleep 3
done
sleep 3
if [ -z "$($COMPOSE ps -q --status running mqtt)" ]; then
  echo "Le broker MQTT ne démarre pas :" >&2
  $COMPOSE logs --tail 15 mqtt >&2
  exit 1
fi
echo "Broker MQTT en ligne : $DOMAIN:8883 (TLS)"
$COMPOSE ps

printf '\n\033[1;32mPong est en ligne.\033[0m\n'
echo "Comptes des bornes (à donner à Nathan, pas en public) :"
cat "$SECRETS/comptes-bornes.txt"
