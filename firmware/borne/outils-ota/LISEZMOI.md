# Mise à jour OTA signée de la borne

« OTA » (*over the air*) : la borne installe un nouveau firmware sans câble USB.
Elle le télécharge en HTTPS sur le VPS, puis l'installe uniquement s'il est
**signé avec la clé privée de Nathan**.

## Principe
| Étape | Où | Ce qui se passe |
| --- | --- | --- |
| 1 | PC de Nathan | `FW_VERSION` est incrémenté dans `config.h`, puis on compile et on exporte le `.bin`. |
| 2 | PC de Nathan | `signer.sh` calcule l'empreinte SHA-256 du `.bin` et signe `pong-borne\|version\|taille\|empreinte` avec la clé privée (ECDSA P-256). |
| 3 | VPS | `publier.sh` dépose `borne-<version>.bin` puis `manifest.json` dans `/srv/pong-firmware`, servi sous `https://…/firmware/`. |
| 4 | Borne | Elle lit le manifeste au démarrage, toutes les 6 h au repos, ou quand on maintient HAUT 4 s sur l'écran d'attente ou le QR. Jamais pendant une partie. |
| 5 | Borne | Elle refuse si la version n'est pas plus récente (pas de retour en arrière) ou si la signature est fausse. |
| 6 | Borne | Elle télécharge dans la **partition libre** en recalculant l'empreinte. Si l'empreinte diffère, elle abandonne et garde l'ancien firmware. Sinon elle active la nouvelle partition et redémarre. |

Ce qui protège vraiment, c'est la signature. Même avec un accès au VPS, on ne peut pas
installer un firmware que Nathan n'a pas signé. TLS protège en plus le transport.

## Une seule fois
1. **Clés.** Dans Git Bash (Windows), depuis ce dossier : `./cles.sh`.
   - La clé privée va dans `~/.pong-ota/cle_privee.pem`. Ne jamais la committer ni l'envoyer.
   - La clé publique s'affiche à l'écran : colle-la dans `config.h` (`OTA_CLE_PUBLIQUE`).
2. **Partition.** Dans l'IDE Arduino, *Outils > Partition Scheme* doit avoir deux partitions d'application
   (par exemple *Default 4MB with spiffs* ou *Minimal SPIFFS (1.9MB APP with OTA)*).
   Si le croquis dépasse 1,2 Mo, choisis *Minimal SPIFFS*.
3. **Premier flash en USB** avec la vraie clé publique. Les mises à jour suivantes passent par le réseau.
4. **VPS (Mathis)** : servir `/srv/pong-firmware` sous `/firmware/`. Voir plus bas.

## À chaque mise à jour
```bash
# 1. config.h : FW_VERSION 1 -> 2
# 2. IDE Arduino : Croquis > Exporter les binaires compilés
cd firmware/borne/outils-ota
./signer.sh ../build/esp32.esp32.esp32doit-devkit-v1/borne.ino.bin
./publier.sh            # demande l'accès SSH au VPS
# 3. Sur la borne : maintenir HAUT 4 s (ou redémarrer). « MAJ », barre de progression, « OK », redémarrage.
```
Le moniteur série affiche `[borne] firmware version 2` au redémarrage.

## Côté VPS (à ajouter par Mathis)
Dans `docker-compose.prod.yml`, ajouter un service qui ne sert que ces fichiers, en lecture seule :
```yaml
  firmware:
    image: caddy:2-alpine
    command: caddy file-server --root /srv --listen :8080
    volumes:
      - /srv/pong-firmware:/srv:ro   # hors de /srv/pong : push.sh (rsync --delete) ne l'efface pas
    networks:
      edge:
        aliases:
          - pong-firmware
    restart: unless-stopped
```
Dans `deploy/pong.caddy`, avant le `handle { reverse_proxy pong-api:3000 }` final :
```
	# Firmware de la borne (mise à jour OTA signée) : fichiers statiques, lecture seule
	handle_path /firmware/* {
		reverse_proxy pong-firmware:8080
	}
```

## Démo
1. Montrer `FW_VERSION` (par exemple 2) et un petit changement visible.
2. Lancer `signer.sh` puis `publier.sh`.
3. Maintenir HAUT 4 s sur la borne : la barre de progression s'affiche, puis la borne redémarre en version 3.
4. **Attaque.** Modifier un octet de `borne-3.bin` sur le VPS ou changer la version dans le manifeste,
   puis relancer la vérification. La borne affiche `ERREUR`, le moniteur série indique « SIGNATURE INVALIDE »
   ou « EMPREINTE DIFFÉRENTE », et l'ancien firmware reste en place.
