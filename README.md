# Pong connecté

Module IoT, MBA 2e année. Mathis : appli mobile et API. Nathan : la borne (ESP32, matrice LED, raquettes).

```
 Téléphone (Expo)  ──HTTP + Socket.IO──▶  API Nest.js  ──SQL──▶  Postgres
                                            │
                                            └──MQTT──▶  Mosquitto  ◀──Wi-Fi──  Borne ESP32
```

| Dossier | Contenu |
| --- | --- |
| `docker-compose.yml` | Postgres, Mosquitto (broker MQTT) et l'API |
| `api/` | API Nest.js + Drizzle : comptes, parties, stats, classement, pont MQTT ↔ appli |
| `app/` | Appli Expo (React Native), D.A. « Pixel soleil » |
| `.github/workflows/ci.yml` | Intégration continue : ESLint, types, tests, sécurité, APK |
| `docs/CONTRAT-BORNE.md` | **Pour Nathan** : tout ce que la borne doit envoyer et recevoir |
| `docs/DEPLOIEMENT.md` | Mise en ligne sur le VPS (https://pong.164-132-199-27.sslip.io) |
| `docker-compose.prod.yml`, `deploy/` | Config de production : Mosquitto sécurisé (TLS, comptes, droits), Caddy, scripts |
| `docs/qr-matrice-exemple.png` | Rendu attendu du QR code sur la matrice 24 × 24 de la borne |
| `outils/borne-virtuelle/` | Borne simulée dans le navigateur (matrice 24 × 24, QR, raquettes) pour tester sans le matériel |
| `firmware/borne/` | Firmware de la borne (Arduino, ESP32), avec mise à jour à distance signée (`outils-ota/`) |

## Lancer le back

Il faut Docker Desktop.

```bash
docker compose up -d --build
docker compose logs -f api      # l'API est joignable sur http://localhost:3001/api
```

- API : `http://localhost:3001/api` (test : `curl localhost:3001/api/health`)
- Broker MQTT pour la borne : port `1883` sur l'IP du Mac
- Postgres : `localhost:5432`, utilisateur / mot de passe / base `pong`

Les tables sont créées automatiquement au démarrage de l'API (migrations dans `api/drizzle/`).

Tout remettre à zéro (base comprise) : `docker compose down -v`.

## Lancer l'appli

```bash
cd app
npm install
npx expo start
```

Scanne le QR code du terminal avec **Expo Go** (le téléphone doit être sur le même Wi-Fi que le Mac).
L'appli trouve l'API toute seule : elle prend l'IP du Mac qui lui sert le code, port 3001.
Si besoin, l'adresse se change dans Réglages → Adresse du serveur, ou avec `EXPO_PUBLIC_API_URL` dans `app/.env`.

Tout fonctionne dans Expo Go, y compris le scan du QR code affiché par la borne.

## Faire une partie

1. La borne se connecte au broker et publie `online` (voir le contrat) : le serveur lui envoie un code,
   qu'elle affiche en **QR code sur sa matrice 24 × 24**.
2. Joueur 1 : onglet MATCH, il scanne le QR de la matrice. Il joue à gauche. La borne affiche aussitôt un nouveau QR.
3. Joueur 2 : il scanne le nouveau QR. Chacun appuie sur « Je suis prêt » ; quand les deux l'ont fait, compte à
   rebours de 5 s sur la matrice et dans les applis, puis la balle part (contre le bot, un seul appui suffit).
4. La borne envoie un `goal` à chaque point ; scores et stats bougent en direct dans les deux applis.
5. À 7 points, le serveur envoie `stop` à la borne et l'appli affiche l'écran de fin. Un nouveau QR s'affiche.

**Alertes** (Réglages) : balle plus rapide qu'un seuil choisi par le joueur, balle de match, borne hors ligne.
Elles s'affichent en bannière dans l'appli, avec vibration, et un son si « Sons rétro » est activé.

Les deux joueurs peuvent aussi arrêter la partie (« Fin du match » des deux côtés) : elle est notée interrompue.

**Joueur 2 au téléphone :** la borne n'a de boutons que pour le joueur 1. Dans une partie à deux, l'appli du
joueur 2 devient une manette dès le compte à rebours : écran paysage plein écran, pouce gauche sur HAUT, pouce droit
sur BAS (appui maintenu), score et latence vers la borne au centre, stats et « Fin du match » dans un panneau.
Onglets masqués, écran qui reste allumé, alertes en bandeau transparent au toucher et sans vibration longue,
raquette lâchée si l'appli passe en arrière-plan ou perd le réseau. Retour en portrait à la fin de la partie.

**Historique :** un match de « Derniers matchs » (accueil) ouvre son détail : résultat, stats et déroulé complet.

**Seul devant la borne ?** Dans la salle d'attente, « Jouer contre le bot » : la borne joue la raquette droite.
Une demande de fin suffit, et ces parties ne comptent pas dans le tableau des scores.

## Tester sans la borne : la borne virtuelle

`outils/borne-virtuelle/index.html` se comporte exactement comme l'ESP32 (même contrat MQTT) : matrice 24 × 24
dessinée à l'écran (QR, attente, compte à rebours, jeu, victoire) et boutons des raquettes.

1. `docker compose up -d` (le broker local accepte aussi le WebSocket, port 9001).
2. Ouvre `outils/borne-virtuelle/index.html` dans Chrome ou Safari sur le Mac, puis « Brancher la borne ».
3. Scanne le QR de l'écran avec l'appli sur deux téléphones (ou deux comptes), puis « Je suis prêt » sur les deux.
4. Joue au clavier (Z/W et S à gauche, ↑ et ↓ à droite), aux boutons, ou coche « Robot » pour jouer seul.

Raccourci : `./outils/borne-virtuelle/lancer.sh` ouvre la borne virtuelle déjà branchée sur le serveur en ligne
(mot de passe de `borne-01` lu sur le VPS par SSH) ; `--local` pour le broker du Mac.

Tester la manette avec un seul téléphone : bouton « TESTER LA MANETTE » de la borne virtuelle. Un joueur 1
« fantôme » rejoint la partie (sa raquette joue seule) ; scanne le nouveau QR avec ton téléphone, la partie se
lance toute seule et ton téléphone devient la manette du joueur 2. « Reset (abort) » arrête la partie.

« Couper le Wi-Fi » simule une panne de la borne (le broker publie son Last Will), « Reset » envoie un `abort`.
Pendant une partie, la borne virtuelle continue en local et renvoie ses buts au rebranchement, comme l'ESP32.

## Tests et intégration continue

```bash
cd api
npm run lint && npm run typecheck
npm run test:unit   # règles simples, sans Docker
npm test            # tout : lance une base et un broker jetables (Docker), puis les supprime
```

Les tests de bout en bout démarrent la vraie API et simulent la borne (MQTT) et deux téléphones (Socket.IO) :
partie complète, doublons de buts, manette, borne débranchée, **broker coupé**, accès refusés. Le broker de test
utilise le même fichier de droits que la production (`deploy/mosquitto/acl`).

À chaque push, GitHub Actions lance ESLint, les types, ces tests, la recherche de secrets dans git et `npm audit` ;
sur `main`, il construit ensuite l'APK (onglet Actions → artefact `pong-apk`) et vérifie qu'il ne demande pas le micro.
Le déploiement reste manuel (`deploy/push.sh`) : la clé SSH du VPS n'est pas confiée à GitHub.

## Choix techniques

- **MQTT** entre la borne et le serveur : c'est un standard de l'IoT (bibliothèque arduino-mqtt sur l'ESP32), et le Last Will
  permet de savoir tout de suite quand une borne tombe.
- **QR code dynamique sur la matrice** pour rejoindre une partie : le code change à chaque joueur, après chaque
  partie et toutes les 5 minutes, donc il faut être devant la borne pour jouer (une photo ou un badge copié ne
  servent à rien). Marche sur iPhone et Android, dans Expo Go, sans matériel en plus.
- **Broker en panne ≠ borne hors ligne** : sans broker, le statut des bornes n'est plus fiable. L'API surveille sa
  propre connexion MQTT, l'annonce aux applis (`broker:status`, bandeau dédié) et dans `/api/health`, et refuse de
  lancer une partie tant que le broker n'est pas revenu.
  Une partie déjà lancée n'est pas perdue : la borne la finit seule et renvoie ses buts au retour du broker, qui les
  garde pour l'API tant qu'elle n'est pas reconnectée (session MQTT persistante).
  La borne, elle, sait jouer seule : l'onglet MATCH remplace alors le scan par « Joue sans réseau » (1 joueur contre
  le bot, 7 points, rien n'est enregistré), et le scan revient tout seul avec le broker. Captures : `docs/preuves/`.
- **Le serveur fait foi pour le score** : la borne envoie les buts, le serveur compte, décide de la fin et
  calcule les stats (buts d'affilée, échange le plus long…).
- Les parties ouvertes sont fermées si l'API redémarre. Si la borne passe hors ligne, une salle d'attente est
  fermée tout de suite ; une partie lancée attend 90 s que la borne revienne (elle joue en local et renvoie ses
  buts, numérotés par `seq` pour ignorer les doublons), puis est notée interrompue.
- **Compte = pseudo + mot de passe, sans e-mail** (minimisation des données, RGPD). On se connecte avec son
  pseudo ; contrepartie assumée : pas de « mot de passe oublié ».

## Variables d'environnement (facultatives)

| Variable | Défaut | Rôle |
| --- | --- | --- |
| `JWT_SECRET` | `change-moi-en-local` | Signature des sessions |
| `TARGET_SCORE` | `7` | Points pour gagner |
| `OFFLINE_GRACE_S` | `90` | Secondes d'attente d'une borne hors ligne avant de noter la partie interrompue |
| `RATE_LIMIT_LOGIN` / `RATE_LIMIT_REGISTER` | `10` / `5` | Connexions / inscriptions par minute et par adresse IP (à relever seulement pour des tests) |

À mettre dans un fichier `.env` à la racine (voir `.env.example`).

## Ce qui n'est pas encore fait

- Pas de notifications push : les alertes (bannière, vibration, son) n'arrivent que si l'appli est ouverte.
- Le `docker-compose.yml` local n'a ni HTTPS ni authentification MQTT ; la version en ligne (`docker-compose.prod.yml`) a les deux.
