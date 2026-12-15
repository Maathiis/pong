# Firmware de la borne (`borne-01`)

Le jeu tourne sur l'ESP32 et ne dépend pas du réseau. MQTT sur TLS sert uniquement
aux événements du contrat `docs/CONTRAT-BORNE.md` (v2.1).

## Installer
0. Fichiers du croquis : `borne.ino`, `borne_types.h`, `config.h`, `reseau.cpp/.h`, `ota.cpp/.h`, `qrcode_gen.c/.h`,
   et `secrets.h` (à créer). Mise à jour par le réseau : `outils-ota/LISEZMOI.md`.
1. Dans l'IDE Arduino, carte **DOIT ESP32 DEVKIT V1**.
2. Installer ces bibliothèques avec le gestionnaire :
   - **Adafruit NeoPixel** ;
   - **MQTT** de *Joel Gaehwiler* ;
   - **ArduinoJson** de *Benoit Blanchon*, version 7.
3. Copier `secrets.example.h` en `secrets.h` dans le même dossier, puis le remplir
   (Wi-Fi du partage de connexion et mot de passe MQTT de `borne-01`).
   `secrets.h` est ignoré par Git : ne jamais le committer ni l'envoyer par message.
4. Ouvrir `borne.ino`, téléverser, puis ouvrir le moniteur série à 115200.

## Ce qu'on doit voir au moniteur série
```
[wifi] connexion à « ... »
[ntp] synchronisation de l'heure.. ok
[mqtt] connexion TLS à pong.164-132-199-27.sslip.io:8883...
[mqtt] connecté, abonné à pong/bornes/borne-01/commands
[cmd] {"type":"qr","code":"PONG:..."}
[qr] affiché : PONG:...
```

## Si ça ne marche pas
| Message | Cause probable |
| --- | --- |
| `[wifi] toujours pas connecté` | Mauvais SSID ou mot de passe, ou partage de connexion en 5 GHz seulement (l'ESP32 ne capte que le 2,4 GHz). |
| `[ntp] échec` | Pas d'accès à Internet par le partage de connexion. |
| `[tls] ... X509 ...` | Le certificat du serveur ne remonte pas à ISRG Root X1 ou X2 (voir `config.h`). |
| `code retour 4` ou `5` | Mot de passe MQTT refusé, ou identifiant différent de `borne-01`. |
| QR non lu par l'appli | Pendant que le QR est affiché : bouton HAUT = luminosité suivante, bouton BAS = inverser les couleurs. Réglages gardés après redémarrage. |

## Comportement
- **État de la connexion** sur la matrice quand il n'y a pas de QR : WIFI, NTP, MQTT, TLS, MDP (mot de passe refusé) ou ON (connecté, en attente du QR).
  Le moniteur série affiche aussi un résumé `[etat]` toutes les 10 s.
- **Hors ligne** : le point rouge clignote en haut à droite et le QR est masqué. Un bouton lance alors
  une partie locale contre le bot, qui n'est envoyée nulle part.
- **Coupure pendant une partie** : le jeu continue. Les buts sont gardés en file et renvoyés à
  l'identique (même `seq`) à la reconnexion. L'attente entre deux essais de reconnexion monte jusqu'à 10 s.
- **Abandon** : maintenir les deux boutons pendant 3 s pendant une partie. La borne envoie un `abort`.
- **Balle de match** : les bords haut et bas pulsent dans la couleur du joueur qui peut gagner.
- **Manette du téléphone** (contrat 2.2) : si `start` contient `"remote": "right"`,
  la raquette droite suit les commandes `pad` (`dir` vaut -1 pour haut, 0 pour arrêt, 1 pour bas).
  Elle s'arrête après 400 ms sans commande. Chaque `pad` contenant `n` reçoit un `pad_ack` en QoS 0, qui sert à mesurer la latence.
  Sinon, c'est le bot qui joue à droite.
- **Mise à jour OTA signée** : maintenir HAUT 4 s sur l'écran d'attente ou le QR (borne en ligne).
  La borne vérifie aussi au démarrage, puis toutes les 6 h au repos. Voir `outils-ota/LISEZMOI.md`.

## Sécurité de la borne (pour le dossier)
| Exigence (ETSI EN 303 645) | Sur la borne |
| --- | --- |
| 5.1 Pas de mot de passe par défaut | Un mot de passe MQTT propre à chaque borne, dans `secrets.h`, hors Git. |
| 5.3 Mise à jour logicielle sécurisée | OTA signée ECDSA P-256 : signature et SHA-256 vérifiés, pas de retour en arrière, l'ancien firmware est gardé en cas d'échec. |
| 5.4 Stockage sûr des paramètres sensibles | Secrets hors du dépôt. Limite : ils sont en clair dans la flash (chiffrement de la flash écarté, voir plus bas). |
| 5.5 Communications sécurisées | MQTT sur TLS (port 8883), certificat du serveur vérifié (ISRG Root X1/X2), heure NTP pour vérifier sa validité. |
| 5.6 Réduire la surface d'attaque | Aucun port ouvert sur l'ESP32 (pas de serveur web ni d'ArduinoOTA), Bluetooth coupé, droits MQTT limités aux topics de la borne. |
| 5.9 Résilience aux coupures | Le jeu continue hors ligne, les buts sont gardés et renvoyés, reconnexion jusqu'à 10 s d'attente. |
| 5.13 Validation des entrées | Commandes JSON analysées, taille limitée, valeurs bornées, matchId vérifié. |
| 6 Données personnelles | Seulement les 3 premières lettres des pseudos, en mémoire vive le temps d'une partie. |

**Limites assumées :**
- **Pas de chiffrement de la flash ni de démarrage sécurisé (Secure Boot).** Ces deux protections
  activent des fusibles électroniques irréversibles : une erreur rendrait l'ESP32 inutilisable avant la démo.
  En contrepartie, quelqu'un qui a la borne en main et un câble USB peut lire la flash (dont le mot de passe MQTT)
  ou la reflasher. Réponse : on change le mot de passe de cette borne sur le broker (un mot de passe par borne).
- Pas de résistance de 330 Ω ni de condensateur sur la matrice. La matrice est alimentée par l'USB,
  avec une limite logicielle à 350 mA.
