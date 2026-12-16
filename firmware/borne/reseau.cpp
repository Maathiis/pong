// =============================================================================
//  reseau.cpp — Tâche réseau de la borne (cœur 0)
//
//  Wi-Fi -> heure NTP (pour vérifier la date du certificat) -> MQTT sur TLS.
//  - TLS : le certificat du serveur est vérifié avec les racines de config.h.
//  - Authentification : identifiant = client id = BORNE_ID, mot de passe dans
//    secrets.h. Le broker n'autorise cette borne que sur ses propres topics.
//  - Dernière volonté : « offline » retenu (QoS 1) publié par le broker si la
//    borne disparaît ; « online » retenu publié à chaque connexion.
//  - Événements (goal, abort) : file en RAM, envoyés dans l'ordre en QoS 1.
//    Un événement n'est retiré qu'après l'accusé (PUBACK) du broker : après une
//    coupure, il est renvoyé à l'identique (même seq).
//  - Reconnexion : attente 1 s, 2 s, 4 s... plafonnée à 10 s.
// =============================================================================
#include <WiFi.h>
#include <WiFiClientSecure.h>
#include <MQTT.h>              // bibliothèque « MQTT » de Joel Gaehwiler (arduino-mqtt)
#include <time.h>
#include "config.h"
#include "secrets.h"           // WIFI_SSID, WIFI_PASS, MQTT_PASS (hors Git)
#include "reseau.h"
#include "ota.h"

namespace {

struct Commande { char txt[CMD_TAILLE]; };
struct Evenement { uint32_t id; char json[EVT_TAILLE]; };
struct Rapide { char json[128]; };

WiFiClientSecure tls;
MQTTClient mqtt(1024);         // tampons d'envoi et de réception
QueueHandle_t fileCommandes;
QueueHandle_t fileRapide;     // pad_ack : QoS 0, perdu si hors ligne (la latence n'a plus de sens)
SemaphoreHandle_t verrou;      // protège la file d'événements (partagée entre les cœurs)
Evenement evts[EVT_MAX];
int tete = 0, nbEvts = 0;
uint32_t prochainId = 1;
volatile bool enLigne = false;
volatile EtatReseau etat = NET_WIFI;
volatile int dernierCode = 0;     // dernier code d'erreur MQTT/TLS, pour le journal

char topicStatus[64], topicCommandes[64], topicEvents[64];

// Appelée par mqtt.loop(), donc dans la tâche réseau : on recopie et on passe au jeu
void recu(String& topic, String& payload) {
  Commande c;
  if (payload.length() >= sizeof c.txt) { Serial.println("[mqtt] commande trop longue, ignorée"); return; }
  memcpy(c.txt, payload.c_str(), payload.length() + 1);
  if (xQueueSend(fileCommandes, &c, 0) != pdTRUE) Serial.println("[mqtt] file de commandes pleine, commande perdue");
  (void)topic;
}

bool heureOk() { return time(nullptr) > 1700000000; }   // après nov. 2023

void attendreHeure() {
  if (heureOk()) return;
  Serial.print("[ntp] synchronisation de l'heure");
  configTime(0, 0, "pool.ntp.org", "time.cloudflare.com", "time.google.com");
  for (int i = 0; i < 30 && !heureOk(); i++) { Serial.print('.'); vTaskDelay(pdMS_TO_TICKS(500)); }
  Serial.println(heureOk() ? " ok" : " échec (on réessaiera)");
}

bool connecterMqtt() {
#if TEST_ROLLBACK
  // Version volontairement cassée pour prouver le retour arrière : jamais de connexion
  Serial.println("[mqtt] TEST_ROLLBACK : connexion volontairement refusée");
  return false;
#endif
  Serial.printf("[mqtt] connexion TLS à %s:%d...\n", MQTT_HOTE, MQTT_PORT);
  tls.stop();
  if (!mqtt.connect(BORNE_ID, BORNE_ID, MQTT_PASS)) {
    // returnCode : 4 = identifiant/mot de passe refusé, 5 = non autorisé
    Serial.printf("[mqtt] échec (erreur %d, code retour %d)\n", (int)mqtt.lastError(), (int)mqtt.returnCode());
    char err[100];
    const int codeTls = tls.lastError(err, sizeof err);
    if (codeTls) Serial.printf("[tls] %s\n", err);
    const int rc = (int)mqtt.returnCode();
    dernierCode = codeTls ? codeTls : rc;
    if (rc == 4 || rc == 5) { etat = NET_MDP; Serial.println("[mqtt] identifiant ou mot de passe refusé : vérifie MQTT_PASS dans secrets.h"); }
    else if (codeTls) etat = NET_TLS;
    else etat = NET_MQTT;
    return false;
  }
  otaConfirmerSiEnEssai();               // une version en essai a fait ses preuves
  // S'abonner AVANT d'annoncer « online » : le serveur répond aussitôt par un qr
  mqtt.subscribe(topicCommandes, 1);
  mqtt.publish(topicStatus, "online", true, 1);
  Serial.printf("[mqtt] connecté, abonné à %s\n", topicCommandes);
  return true;
}

// Envoie les événements en attente, dans l'ordre. Retire seulement après PUBACK.
void viderFile() {
  for (int n = 0; n < 4; n++) {
    Evenement e;
    xSemaphoreTake(verrou, portMAX_DELAY);
    const bool vide = nbEvts == 0;
    if (!vide) e = evts[tete];
    xSemaphoreGive(verrou);
    if (vide) return;
    if (!mqtt.publish(topicEvents, e.json, false, 1)) {   // QoS 1 : attend l'accusé
      Serial.println("[mqtt] envoi échoué, l'événement reste en file");
      return;
    }
    xSemaphoreTake(verrou, portMAX_DELAY);
    // La file a pu être vidée entre-temps (abandon) : on ne retire que le bon
    if (nbEvts > 0 && evts[tete].id == e.id) { tete = (tete + 1) % EVT_MAX; nbEvts--; }
    xSemaphoreGive(verrou);
    Serial.printf("[mqtt] -> events %s\n", e.json);
  }
}

void tacheReseau(void*) {
  uint32_t attente = 1000, horsWifiDepuis = millis();
  for (;;) {
    // 1. Wi-Fi (reconnexion automatique ; on relance si ça dure)
    if (WiFi.status() != WL_CONNECTED) {
      enLigne = false;
      etat = NET_WIFI;
      if (millis() - horsWifiDepuis > 15000) {
        Serial.printf("[wifi] toujours pas connecté à « %s », nouvel essai\n", WIFI_SSID);
        WiFi.disconnect();
        WiFi.begin(WIFI_SSID, WIFI_PASS);
        horsWifiDepuis = millis();
      }
      vTaskDelay(pdMS_TO_TICKS(250));
      continue;
    }
    horsWifiDepuis = millis();

    // 2. Heure (le certificat TLS a une date de validité)
    if (!heureOk()) { etat = NET_HEURE; attendreHeure(); if (!heureOk()) { vTaskDelay(pdMS_TO_TICKS(2000)); continue; } }

    // 3. Mise à jour OTA : au démarrage, toutes les 6 h ou à la demande, jamais en partie.
    //    Si la borne est connectée, elle se déclare d'abord hors ligne pour que le
    //    serveur ne lance pas de partie pendant le téléchargement.
    if (otaDoitVerifier()) {
      if (mqtt.connected()) {
        mqtt.publish(topicStatus, "offline", true, 1);
        mqtt.disconnect();
      }
      enLigne = false;
      etat = NET_MQTT;
      otaExecuter();                       // redémarre la borne si une mise à jour est installée
      continue;
    }

    // 4. MQTT
    if (!mqtt.connected()) {
      if (enLigne) Serial.println("[mqtt] connexion perdue");
      enLigne = false;
      if (etat == NET_OK || etat == NET_WIFI || etat == NET_HEURE) etat = NET_MQTT;
      if (!connecterMqtt()) {
        Serial.printf("[mqtt] nouvel essai dans %u s\n", (unsigned)(attente / 1000));
        vTaskDelay(pdMS_TO_TICKS(attente));
        attente = attente >= 5000 ? 10000 : attente * 2;
        continue;
      }
      attente = 1000;
      enLigne = true;
      etat = NET_OK;
    }
    mqtt.loop();
    Rapide r;
    while (xQueueReceive(fileRapide, &r, 0) == pdTRUE) mqtt.publish(topicEvents, r.json, false, 0);
    viderFile();
    vTaskDelay(pdMS_TO_TICKS(10));
  }
}

}  // namespace

void reseauDemarrer() {
  snprintf(topicStatus, sizeof topicStatus, "pong/bornes/%s/status", BORNE_ID);
  snprintf(topicCommandes, sizeof topicCommandes, "pong/bornes/%s/commands", BORNE_ID);
  snprintf(topicEvents, sizeof topicEvents, "pong/bornes/%s/events", BORNE_ID);
  fileCommandes = xQueueCreate(8, sizeof(Commande));
  verrou = xSemaphoreCreateMutex();
  fileRapide = xQueueCreate(8, sizeof(Rapide));

  WiFi.mode(WIFI_STA);
  WiFi.setSleep(false);                 // latence plus faible sur le partage de connexion
  WiFi.setAutoReconnect(true);
  WiFi.begin(WIFI_SSID, WIFI_PASS);
  Serial.printf("[wifi] connexion à « %s »\n", WIFI_SSID);

  tls.setCACert(CA_RACINES);            // vérifie le certificat du serveur
  mqtt.begin(MQTT_HOTE, MQTT_PORT, tls);
  mqtt.setKeepAlive(MQTT_KEEPALIVE_S);
  mqtt.setCleanSession(true);
  mqtt.setTimeout(5000);                // ms : attente d'un accusé du broker
  mqtt.setWill(topicStatus, "offline", true, 1);
  mqtt.onMessage(recu);

  // Pile large : la poignée de main TLS (mbedTLS) en consomme beaucoup
  xTaskCreatePinnedToCore(tacheReseau, "reseau", 12288, nullptr, 1, nullptr, 0);
}

bool reseauEnLigne() { return enLigne; }
EtatReseau reseauEtat() { return etat; }

void reseauJournal() {
  static const char* NOMS[] = {"pas de Wi-Fi", "heure en cours", "connexion MQTT", "erreur TLS", "mot de passe refusé", "connecté"};
  if (WiFi.status() == WL_CONNECTED)
    Serial.printf("[etat] Wi-Fi « %s » ok, IP %s, signal %d dBm | MQTT : %s | %d événement(s) en file\n",
                  WIFI_SSID, WiFi.localIP().toString().c_str(), (int)WiFi.RSSI(), NOMS[etat], reseauEnAttente());
  else
    Serial.printf("[etat] Wi-Fi « %s » NON connecté (statut %d) | MQTT : %s\n", WIFI_SSID, (int)WiFi.status(), NOMS[etat]);
  if (etat == NET_TLS || etat == NET_MDP || etat == NET_MQTT) Serial.printf("[etat] dernier code d'erreur : %d\n", (int)dernierCode);
}

bool reseauCommande(char* dst, size_t taille) {
  Commande c;
  if (xQueueReceive(fileCommandes, &c, 0) != pdTRUE) return false;
  strlcpy(dst, c.txt, taille);
  return true;
}

void reseauEvenement(const char* json) {
  xSemaphoreTake(verrou, portMAX_DELAY);
  if (nbEvts < EVT_MAX) {
    Evenement& e = evts[(tete + nbEvts) % EVT_MAX];
    e.id = prochainId++;
    strlcpy(e.json, json, sizeof e.json);
    nbEvts++;
  } else {
    Serial.println("[mqtt] file d'événements pleine, événement perdu");
  }
  const int n = nbEvts;
  xSemaphoreGive(verrou);
  if (!enLigne) Serial.printf("[mqtt] hors ligne : événement gardé (%d en file)\n", n);
}

void reseauEvenementRapide(const char* json) {
  if (!enLigne) return;
  Rapide r;
  strlcpy(r.json, json, sizeof r.json);
  xQueueSend(fileRapide, &r, 0);        // file pleine : on laisse tomber
}

void reseauViderEvenements() {
  xSemaphoreTake(verrou, portMAX_DELAY);
  tete = nbEvts = 0;
  xSemaphoreGive(verrou);
}

int reseauEnAttente() {
  xSemaphoreTake(verrou, portMAX_DELAY);
  const int n = nbEvts;
  xSemaphoreGive(verrou);
  return n;
}
