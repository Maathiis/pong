// =============================================================================
//  ota.cpp — Mise à jour signée du firmware, téléchargée sur le VPS en HTTPS
//
//  1. La borne lit le manifeste OTA_MANIFESTE (config.h) :
//       { "version": 4, "url": "https://.../borne-4.bin", "size": 1093456,
//         "sha256": "<64 caractères hexa>", "signature": "<base64>" }
//  2. Elle refuse si version <= FW_VERSION (pas de retour à une version plus
//     ancienne, qui pourrait avoir une faille connue).
//  3. Elle vérifie la signature ECDSA P-256 du message
//       « pong-borne|<version>|<size>|<sha256> »
//     avec la clé PUBLIQUE de config.h. Seule la clé PRIVÉE de Nathan (jamais
//     dans Git) peut produire cette signature : le manifeste et donc l'empreinte
//     du firmware sont authentiques.
//  4. Elle télécharge le .bin dans la partition libre (l'ancien firmware reste
//     intact) en calculant son SHA-256 au passage.
//  5. Elle n'active la nouvelle partition que si l'empreinte correspond. Sinon
//     elle abandonne et garde l'ancien firmware. Puis elle redémarre.
//
//  6. Au redémarrage, la nouvelle version est « en essai » : elle doit joindre le
//     serveur MQTT en moins de 3 minutes. Sinon, ou si elle plante avant, la borne
//     revient toute seule à la version précédente (retour arrière automatique).
//
//  TLS (racines de config.h) protège en plus le transport, mais la sécurité
//  repose sur la signature : même un serveur compromis ne peut pas installer
//  un firmware qui n'a pas été signé par Nathan.
// =============================================================================
#include <WiFi.h>
#include <WiFiClientSecure.h>
#include <HTTPClient.h>
#include <Update.h>
#include <Preferences.h>
#include <ArduinoJson.h>
#include <mbedtls/md.h>
#include <mbedtls/pk.h>
#include <mbedtls/base64.h>
#include <esp_ota_ops.h>
#include "config.h"
#include "ota.h"

// Le cœur Arduino valide d'office une nouvelle version au démarrage. En renvoyant
// true, on lui dit qu'on la validera nous-mêmes, après une connexion réussie.
extern "C" bool verifyRollbackLater() { return true; }

namespace {
const uint32_t DELAI_ESSAI_MS = 3UL * 60 * 1000;   // 3 min pour joindre le serveur
volatile bool enEssai = false;
uint32_t debutEssai = 0;
volatile EtatOta etat = OTA_RIEN;
volatile int pourcent = 0;
volatile uint32_t finEtat = 0;        // moment où l'état final (à jour, erreur) a été atteint
volatile bool demande = true;         // true : vérification au démarrage
SemaphoreHandle_t verrouFlash = nullptr;   // LED et flash ne travaillent jamais en même temps
volatile bool jeuLibre = true;          // au démarrage, la borne est au repos
uint32_t derniereVerif = 0;
const uint32_t PERIODE_MS = 6UL * 3600 * 1000;   // toutes les 6 h au repos

void fin(EtatOta e, const char* pourquoi) {
  Serial.printf("[ota] %s\n", pourquoi);
  etat = e;
  finEtat = millis();
}

bool hexa64(const char* s) {
  if (strlen(s) != 64) return false;
  for (int i = 0; i < 64; i++) if (!isxdigit((unsigned char)s[i])) return false;
  return true;
}
}  // namespace

// ----------------------------------------------------------------------------- côté jeu
void otaPreparer() { if (!verrouFlash) verrouFlash = xSemaphoreCreateMutex(); }
void otaPrendreAffichage() { if (verrouFlash) xSemaphoreTake(verrouFlash, portMAX_DELAY); }
void otaRendreAffichage() { if (verrouFlash) xSemaphoreGive(verrouFlash); }

void otaDemanderVerif() { demande = true; }
void otaJeuLibre(bool libre) { jeuLibre = libre; }
int otaPourcent() { return pourcent; }
EtatOta otaEtat() {
  // « à jour » et « erreur » restent affichés 3 s, puis on revient au jeu
  if ((etat == OTA_A_JOUR || etat == OTA_ERREUR) && millis() - finEtat > 3000) return OTA_RIEN;
  return etat;
}

// ----------------------------------------------------------------------------- retour arrière
void otaVerifierDemarrage() {
  const esp_partition_t* courante = esp_ota_get_running_partition();
  esp_ota_img_states_t st = ESP_OTA_IMG_UNDEFINED;
  if (courante) esp_ota_get_state_partition(courante, &st);
  Preferences prefs;
  prefs.begin("ota", true);
  const long tentee = prefs.getLong("tentee", 0);
  prefs.end();
  if (st == ESP_OTA_IMG_PENDING_VERIFY) {
    enEssai = true;
    debutEssai = millis();
    Serial.printf("[ota] version %d EN ESSAI : elle doit joindre le serveur en %lu s, sinon retour à la précédente\n",
                  FW_VERSION, (unsigned long)(DELAI_ESSAI_MS / 1000));
  } else if (tentee == FW_VERSION && st != ESP_OTA_IMG_VALID) {
    // Installée par OTA mais jamais passée « en essai » : le bootloader de ce cœur
    // ne gère pas le retour arrière. La signature et l'empreinte restent vérifiées.
    Serial.println("[ota] retour arrière automatique NON pris en charge par ce bootloader");
  } else {
    Serial.printf("[ota] version %d validée (retour arrière automatique actif pour la prochaine mise à jour)\n", FW_VERSION);
  }
}

void otaConfirmerSiEnEssai() {
  if (!enEssai) return;
  enEssai = false;
  if (esp_ota_mark_app_valid_cancel_rollback() == ESP_OK)
    Serial.printf("[ota] version %d VALIDÉE : connexion au serveur réussie, elle est gardée\n", FW_VERSION);
}

void otaSurveillerEssai() {
  if (!enEssai || millis() - debutEssai < DELAI_ESSAI_MS) return;
  Serial.println("[ota] la nouvelle version n'a pas joint le serveur à temps : RETOUR À LA VERSION PRÉCÉDENTE");
  delay(300);
  esp_ota_mark_app_invalid_rollback_and_reboot();   // redémarre sur l'ancienne partition
}

// ----------------------------------------------------------------------------- signature
bool otaVerifierSignature(const char* message, const char* signatureBase64) {
  uint8_t sig[160];
  size_t lsig = 0;
  if (mbedtls_base64_decode(sig, sizeof sig, &lsig, (const uint8_t*)signatureBase64, strlen(signatureBase64)) != 0) return false;

  // SHA-256 du message (API « md » : identique avec mbedTLS 2 et 3, donc cœur ESP32 2.x et 3.x)
  uint8_t h[32];
  if (mbedtls_md(mbedtls_md_info_from_type(MBEDTLS_MD_SHA256), (const uint8_t*)message, strlen(message), h) != 0) return false;

  mbedtls_pk_context pk;
  mbedtls_pk_init(&pk);
  // +1 : mbedTLS veut le '\0' final pour une clé au format PEM
  int r = mbedtls_pk_parse_public_key(&pk, (const uint8_t*)OTA_CLE_PUBLIQUE, strlen(OTA_CLE_PUBLIQUE) + 1);
  if (r != 0) Serial.println("[ota] clé publique absente ou invalide dans config.h : mise à jour refusée");
  else r = mbedtls_pk_verify(&pk, MBEDTLS_MD_SHA256, h, sizeof h, sig, lsig);
  mbedtls_pk_free(&pk);
  return r == 0;
}

// ----------------------------------------------------------------------------- côté réseau
bool otaDoitVerifier() {
  if (!jeuLibre) return false;
  return demande || (millis() - derniereVerif > PERIODE_MS);
}

void otaExecuter() {
  demande = false;
  derniereVerif = millis();
  etat = OTA_VERIF;
  pourcent = 0;
  Serial.printf("[ota] version actuelle %d, lecture de %s\n", FW_VERSION, OTA_MANIFESTE);

  WiFiClientSecure tls;
  tls.setCACert(CA_RACINES);
  HTTPClient http;
  http.setTimeout(10000);

  // 1. Manifeste
  if (!http.begin(tls, OTA_MANIFESTE)) return fin(OTA_ERREUR, "adresse du manifeste invalide");
  const int code = http.GET();
  if (code == 404) { http.end(); return fin(OTA_A_JOUR, "aucune mise à jour publiée"); }
  if (code != 200) { http.end(); Serial.printf("[ota] HTTP %d\n", code); return fin(OTA_ERREUR, "manifeste illisible"); }
  const String corps = http.getString();
  http.end();

  JsonDocument doc;
  if (deserializeJson(doc, corps)) return fin(OTA_ERREUR, "manifeste : JSON invalide");
  const long version = doc["version"] | 0L;
  const long taille = doc["size"] | 0L;
  const char* url = doc["url"] | "";
  const char* sha = doc["sha256"] | "";
  const char* signature = doc["signature"] | "";

  if (version <= FW_VERSION) {
    Serial.printf("[ota] version publiée %ld, installée %d\n", version, FW_VERSION);
    return fin(OTA_A_JOUR, "déjà à jour");
  }
  if (strncmp(url, "https://", 8) != 0 || taille <= 0 || !hexa64(sha)) return fin(OTA_ERREUR, "manifeste incomplet");

  // Garde-fou : cette version a déjà été installée, mais le firmware qui tourne annonce
  // toujours une version plus ancienne -> FW_VERSION n'a pas été incrémenté avant la
  // compilation. Sans ça, la borne se mettrait à jour en boucle.
  Preferences prefs;
  prefs.begin("ota", false);
  if (prefs.getLong("tentee", 0) == version) {
    prefs.end();
    return fin(OTA_ERREUR, "version déjà essayée (retour arrière, ou FW_VERSION pas incrémenté) : publier une version plus récente");
  }

  // 2. Signature du manifeste (avant de télécharger quoi que ce soit)
  char message[160];
  snprintf(message, sizeof message, "pong-borne|%ld|%ld|%s", version, taille, sha);
  if (!otaVerifierSignature(message, signature)) { prefs.end(); return fin(OTA_ERREUR, "SIGNATURE INVALIDE : mise à jour refusée"); }
  Serial.printf("[ota] signature valide, version %ld (%ld octets)\n", version, taille);

  // 3. Téléchargement dans la partition libre, avec calcul du SHA-256
  if (!http.begin(tls, url)) { prefs.end(); return fin(OTA_ERREUR, "adresse du firmware invalide"); }
  if (http.GET() != 200 || http.getSize() != taille) { http.end(); prefs.end(); return fin(OTA_ERREUR, "téléchargement impossible ou taille différente"); }
  if (!Update.begin(taille)) {
    http.end(); prefs.end();
    return fin(OTA_ERREUR, "pas assez de place : schéma de partition avec OTA requis");
  }
  etat = OTA_TELECHARGE;

  mbedtls_md_context_t md;
  mbedtls_md_init(&md);
  mbedtls_md_setup(&md, mbedtls_md_info_from_type(MBEDTLS_MD_SHA256), 0);
  mbedtls_md_starts(&md);

  // auto : WiFiClient* avec le cœur ESP32 2.x, NetworkClient* avec le cœur 3.x
  auto* flux = http.getStreamPtr();
  static uint8_t tampon[2048];
  long recu = 0;
  uint32_t dernierOctet = millis();
  bool ok = true;
  while (recu < taille) {
    const int dispo = flux->available();
    if (dispo > 0) {
      int n = dispo < (int)sizeof tampon ? dispo : (int)sizeof tampon;
      if (n > taille - recu) n = taille - recu;
      n = flux->readBytes(tampon, n);
      if (n <= 0) continue;
      otaPrendreAffichage();               // pas d'écriture en flash pendant un envoi aux LED
      const size_t ecrit = Update.write(tampon, n);
      otaRendreAffichage();
      if (ecrit != (size_t)n) { ok = false; Serial.println("[ota] écriture en flash échouée"); break; }
      mbedtls_md_update(&md, tampon, n);
      recu += n;
      pourcent = (int)(recu * 100 / taille);
      dernierOctet = millis();
    } else if (!http.connected() || millis() - dernierOctet > 20000) {
      ok = false; Serial.println("[ota] téléchargement interrompu"); break;
    } else {
      vTaskDelay(pdMS_TO_TICKS(2));
    }
  }
  http.end();
  uint8_t h[32];
  mbedtls_md_finish(&md, h);
  mbedtls_md_free(&md);

  // 4. Le firmware reçu est-il bien celui qui a été signé ?
  char calcule[65];
  for (int i = 0; i < 32; i++) sprintf(calcule + 2 * i, "%02x", h[i]);
  if (ok && strcasecmp(calcule, sha) != 0) { ok = false; Serial.println("[ota] EMPREINTE DIFFÉRENTE : firmware altéré, refusé"); }
  if (!ok) { Update.abort(); prefs.end(); return fin(OTA_ERREUR, "mise à jour abandonnée, l'ancien firmware est gardé"); }

  // 5. Activation puis redémarrage
  otaPrendreAffichage();
  const bool active = Update.end(true);   // écrit aussi en flash
  otaRendreAffichage();
  if (!active) { prefs.end(); Serial.printf("[ota] Update.end : %s\n", Update.errorString()); return fin(OTA_ERREUR, "activation impossible"); }
  prefs.putLong("tentee", version);
  prefs.end();
  etat = OTA_REDEMARRE;
  Serial.printf("[ota] version %ld installée, redémarrage\n", version);
  delay(1500);
  ESP.restart();
}
