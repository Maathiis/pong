// =============================================================================
//  borne.ino — Firmware final de la borne Pong connectée (borne-01)
//
//  Carte : DOIT ESP32 DEVKIT V1 (IDE Arduino, cœur esp32 d'Espressif)
//  Bibliothèques (gestionnaire de bibliothèques de l'IDE) :
//    - Adafruit NeoPixel            (matrice)
//    - MQTT de Joel Gaehwiler       (« arduino-mqtt » : QoS 1 en envoi)
//    - ArduinoJson de Benoit Blanchon, version 7
//  Fichiers du croquis : borne.ino, borne_types.h, config.h, reseau.h/.cpp,
//  qrcode_gen.c/.h (QRCode de ricmoo, renommé), secrets.h (à créer, voir README).
//
//  Matériel :
//    Matrice 3 x 3 modules M5Stack Unit Puzzle (24 x 24 LED), données sur D13
//    Joueur de gauche : HAUT sur D25, BAS sur D26 (bornes NO -> GPIO, C -> GND)
//    La raquette de droite est toujours tenue par le bot (pas de joueur 2).
//
//  Répartition du travail :
//    - cœur 1 (loop) : jeu à pas fixe ~60 Hz, boutons, rendu, animations.
//      Le jeu ne passe JAMAIS par le réseau : une coupure ne le fige pas.
//    - cœur 0 (reseau.cpp) : Wi-Fi, heure NTP, MQTT sur TLS (port 8883),
//      file des événements renvoyés à l'identique après une coupure.
//
//  Contrat : docs/CONTRAT-BORNE.md (v2.1) du dépôt.
//    commands reçues : qr, lobby, start, score, stop
//    events envoyés  : goal (avec seq), abort
//    status          : online (retenu) / offline (dernière volonté)
//
//  Secours sans réseau : si la borne n'a ni QR ni salle d'attente (hors ligne),
//  un appui sur un bouton lance une partie locale contre le bot, jamais envoyée.
//  Partie solo : au repos (QR affiché), les deux boutons maintenus 3 s -> partie
//  locale contre le bot, sans téléphone. Elle n'est pas enregistrée, et une partie
//  lancée depuis l'appli (start du serveur) la remplace.
//  Abandon : les deux boutons maintenus 3 s pendant une partie -> event abort.
// =============================================================================
#include <Adafruit_NeoPixel.h>
#include <ArduinoJson.h>
#include <Preferences.h>       // réglages du QR gardés après un redémarrage (NVS)
#include <math.h>
#include "borne_types.h"   // types et prototypes (obligatoire avec l'IDE Arduino)
#include "config.h"
#include "reseau.h"
#include "ota.h"
#include "qrcode_gen.h"

// ----------------------------------------------------------------------------- réglages
#define PIN_MATRICE   13
#define LUM_NORMALE   25        // ~10 % (recommandation M5Stack)
#define BUDGET_MA     350       // courant max estimé des LED (alimentation USB)
#define BUDGET_QR_MA  400       // un peu plus pour le QR (affichage fixe, sans animation)
// QR : réglable SUR LA BORNE pendant qu'il est affiché, sans reflasher :
//   bouton HAUT = luminosité suivante, bouton BAS = inverser les couleurs.
// Les réglages sont gardés en mémoire (ils survivent à un redémarrage).
// QR en blanc. Le limiteur de courant (BUDGET_QR_MA) plafonne la luminosité
// réelle vers ~17/255 avec le fond allumé et ~23/255 inversé : au-delà, monter
// le niveau ne change plus rien (l'USB ne peut pas fournir plus).
const uint8_t NIVEAUX_QR[] = {8, 12, 16, 20, 25};
const RGB COULEUR_QR = {255, 255, 255};
const char* PSEUDO_LOCAL = "J1";      // partie locale de secours (hors ligne)

#define PIN_J1_HAUT 25
#define PIN_J1_BAS  26
#define VITESSE_JOUEUR 0.45f        // px par tick : la raquette avance tant que le bouton est maintenu
#define DUREE_ABANDON_MS 3000       // les deux boutons maintenus -> abandon
#define DUREE_SOLO_MS 3000          // au repos, les deux boutons maintenus -> partie solo contre le bot

// ----------------------------------------------------------------------------- matrice
#define NB_MODULES 9
#define W 24
#define H 24
#define NB_LEDS (NB_MODULES * 64)
Adafruit_NeoPixel strip(NB_LEDS, PIN_MATRICE, NEO_GRB + NEO_KHZ800);

// Placement des modules (calé sur le montage du 26/11)
const Module MODULES[NB_MODULES] = {
  {0, 0, 3, false}, {1, 0, 3, false}, {2, 0, 3, false},
  {2, 1, 1, false}, {1, 1, 1, false}, {0, 1, 1, false},
  {0, 2, 3, false}, {1, 2, 3, false}, {2, 2, 3, false},
};
uint16_t carte[H][W];
uint8_t  fb[H][W][3];

void construireCarte() {
  for (uint8_t m = 0; m < NB_MODULES; m++) {
    const Module& md = MODULES[m];
    for (uint8_t ny = 0; ny < 8; ny++)
      for (uint8_t nx = 0; nx < 8; nx++) {
        uint8_t dx, dy;
        switch (md.rot & 3) {
          case 0:  dx = nx;     dy = ny;     break;
          case 1:  dx = 7 - ny; dy = nx;     break;
          case 2:  dx = 7 - nx; dy = 7 - ny; break;
          default: dx = ny;     dy = 7 - nx; break;
        }
        if (md.miroir) dx = 7 - dx;
        carte[md.gy * 8 + dy][md.gx * 8 + dx] = m * 64 + ny * 8 + nx;
      }
  }
}

// ----------------------------------------------------------------------------- couleurs
const RGB CYAN   = {0, 230, 255};     // joueur de gauche
const RGB ORANGE = {255, 90, 0};      // joueur de droite
const RGB BLANC  = {255, 255, 255};
const RGB ROSE   = {255, 0, 140};
const RGB VERT   = {40, 255, 90};
const RGB ROUGE  = {255, 0, 30};
const RGB OR_    = {255, 190, 30};

inline uint8_t sat8(int v) { return v < 0 ? 0 : (v > 255 ? 255 : v); }
RGB echelle(RGB c, float k) { return {sat8(c.r * k), sat8(c.g * k), sat8(c.b * k)}; }
RGB hsv(uint16_t h, uint8_t s, uint8_t v) {
  const uint32_t c = Adafruit_NeoPixel::ColorHSV(h, s, v);
  return {(uint8_t)(c >> 16), (uint8_t)(c >> 8), (uint8_t)c};
}
float aleaf(float a, float b) { return a + (b - a) * (random(10000) / 10000.0f); }

// ----------------------------------------------------------------------------- dessin
void effacer() { memset(fb, 0, sizeof fb); }
void estomper(uint8_t garde) {
  uint8_t* p = &fb[0][0][0];
  for (int i = 0; i < W * H * 3; i++) p[i] = (p[i] * garde) >> 8;
}
void px(int x, int y, RGB c) {
  if (x < 0 || y < 0 || x >= W || y >= H) return;
  fb[y][x][0] = c.r; fb[y][x][1] = c.g; fb[y][x][2] = c.b;
}
void pxAdd(int x, int y, RGB c) {
  if (x < 0 || y < 0 || x >= W || y >= H) return;
  fb[y][x][0] = sat8(fb[y][x][0] + c.r);
  fb[y][x][1] = sat8(fb[y][x][1] + c.g);
  fb[y][x][2] = sat8(fb[y][x][2] + c.b);
}

// Police 3 x 5 (bit 2 = colonne de gauche)
const uint8_t FONT_CHIFFRES[10][5] = {
  {7,5,5,5,7}, {2,6,2,2,7}, {7,1,7,4,7}, {7,1,3,1,7}, {5,5,7,1,1},
  {7,4,7,1,7}, {7,4,7,5,7}, {7,1,1,2,2}, {7,5,7,5,7}, {7,5,7,1,7} };
const uint8_t FONT_LETTRES[26][5] = {
  {2,5,7,5,5}, {6,5,6,5,6}, {3,4,4,4,3}, {6,5,5,5,6}, {7,4,6,4,7},
  {7,4,6,4,4}, {3,4,5,5,3}, {5,5,7,5,5}, {7,2,2,2,7}, {1,1,1,5,2},
  {5,5,6,5,5}, {4,4,4,4,7}, {5,7,7,5,5}, {6,5,5,5,5}, {2,5,5,5,2},
  {6,5,6,4,4}, {2,5,5,6,3}, {6,5,6,5,5}, {3,4,2,1,6}, {7,2,2,2,2},
  {5,5,5,5,7}, {5,5,5,5,2}, {5,5,7,7,5}, {5,5,2,5,5}, {5,5,2,2,2}, {7,1,2,4,7} };
const uint8_t G_INTERRO[5] = {7,1,2,0,2}, G_EXCLAM[5] = {2,2,2,0,2},
              G_TIRET[5] = {0,0,7,0,0},   G_VIDE[5] = {0,0,0,0,0};

const uint8_t* glyphe(char c) {
  if (c >= 'a' && c <= 'z') c -= 32;
  if (c >= 'A' && c <= 'Z') return FONT_LETTRES[c - 'A'];
  if (c >= '0' && c <= '9') return FONT_CHIFFRES[c - '0'];
  if (c == '?') return G_INTERRO;
  if (c == '!') return G_EXCLAM;
  if (c == '-') return G_TIRET;
  return G_VIDE;
}
int largeurTexte(const char* s, int k) { int n = strlen(s); return n ? n * 4 * k - k : 0; }
void caractere(int x, int y, char c, RGB coul, int k, bool add) {
  const uint8_t* g = glyphe(c);
  for (int l = 0; l < 5; l++)
    for (int col = 0; col < 3; col++)
      if (g[l] & (4 >> col))
        for (int dy = 0; dy < k; dy++)
          for (int dx = 0; dx < k; dx++)
            add ? pxAdd(x + col * k + dx, y + l * k + dy, coul) : px(x + col * k + dx, y + l * k + dy, coul);
}
void texte(int x, int y, const char* s, RGB c, int k, bool add) {
  for (; *s; ++s, x += 4 * k) caractere(x, y, *s, c, k, add);
}
void texteCentre(int y, const char* s, RGB c, int k, int decalX) {
  texte((W - largeurTexte(s, k)) / 2 + decalX, y, s, c, k);
}
// Chaque lettre a sa teinte et ondule verticalement
void texteArcEnCiel(int y, const char* s, int k, uint32_t t, float ampli) {
  int x = (W - largeurTexte(s, k)) / 2;
  for (int i = 0; s[i]; i++, x += 4 * k) {
    const int dy = (int)roundf(sinf(t * 0.008f + i * 1.1f) * ampli);
    caractere(x, y + dy, s[i], hsv(t * 40 + i * 9000), k);
  }
}

// ----------------------------------------------------------------------------- particules
Particule parts[120];
void ajouterParticule(float x, float y, float vx, float vy, float vie, RGB c, float gravite) {
  for (auto& p : parts)
    if (p.vie <= 0) { p = {x, y, vx, vy, vie, vie, gravite, c}; return; }
}
void explosion(float x, float y, RGB c, int n, float vitesse, float gravite) {
  for (int i = 0; i < n; i++) {
    const float a = aleaf(0, 6.2832f), v = aleaf(0.3f, 1.0f) * vitesse;
    const RGB coul = random(4) == 0 ? BLANC : c;
    ajouterParticule(x, y, cosf(a) * v, sinf(a) * v, aleaf(0.5f, 1.1f), coul, gravite);
  }
}
void majParticules(float dt) {
  for (auto& p : parts) {
    if (p.vie <= 0) continue;
    p.vie -= dt;
    p.vy += p.gravite * dt;
    p.x += p.vx * dt; p.y += p.vy * dt;
    pxAdd((int)p.x, (int)p.y, echelle(p.c, p.vie / p.vieMax));
  }
}
void viderParticules() { for (auto& p : parts) p.vie = 0; }

// Ondes de choc (anneaux qui s'agrandissent)
Onde ondes[4];
void ajouterOnde(float cx, float cy, RGB c, float v) {
  for (auto& o : ondes) if (o.vie <= 0) { o = {cx, cy, 0, v, 1.0f, c}; return; }
}
void majOndes(float dt) {
  for (auto& o : ondes) {
    if (o.vie <= 0) continue;
    o.r += o.v * dt; o.vie -= dt * 1.4f;
    for (int y = 0; y < H; y++)
      for (int x = 0; x < W; x++) {
        const float d = fabsf(sqrtf((x - o.cx) * (x - o.cx) + (y - o.cy) * (y - o.cy)) - o.r);
        if (d < 1.2f) pxAdd(x, y, echelle(o.c, (1.2f - d) * o.vie));
      }
  }
}

// ----------------------------------------------------------------------------- QR code
// Le serveur envoie un code (ex. « PONG:7K3QX9MZ »), la borne le transforme en
// QR version 1 (21 x 21), correction Q, avec 1 pixel de marge dans le 24 x 24.
// Le code change souvent : une photo d'un ancien QR ne sert plus à rien.
bool qrMat[21][21];
bool qrValide = false;              // un QR est à afficher
uint8_t qrNiveau = 4;               // index dans NIVEAUX_QR
bool qrInverse = false;             // false = fond allumé, modules éteints (rendu du contrat)
Preferences prefs;
char qrCode[20] = "";

bool genererQR(const char* code) {
  char maj[20];
  size_t n = 0;
  for (; code[n] && n < sizeof maj - 1; n++) maj[n] = toupper((unsigned char)code[n]);
  maj[n] = 0;
  QRCode qr;
  uint8_t buf[qrcode_getBufferSize(1)];
  // version 1, niveau Q : 16 caractères max en alphanumérique (A-Z, 0-9, « : »...)
  if (qrcode_initText(&qr, buf, 1, ECC_QUARTILE, maj) != 0 || qr.size != 21) {
    Serial.printf("[qr] code impossible à encoder en version 1 : %s\n", maj);
    return false;
  }
  for (int y = 0; y < 21; y++)
    for (int x = 0; x < 21; x++) qrMat[y][x] = qrcode_getModule(&qr, x, y);
  strlcpy(qrCode, maj, sizeof qrCode);
  Serial.printf("[qr] affiché : %s\n", qrCode);
  return true;
}
void dessinerQR() {
  for (int y = 0; y < H; y++)
    for (int x = 0; x < W; x++) {
      const int qx = x - 1, qy = y - 1;
      const bool sombre = qx >= 0 && qx < 21 && qy >= 0 && qy < 21 && qrMat[qy][qx];
      px(x, y, (sombre == qrInverse) ? COULEUR_QR : RGB{0, 0, 0});
    }
}

// ----------------------------------------------------------------------------- affichage
uint16_t budgetMa = BUDGET_MA;
void afficher(uint8_t luminosite, float fondu) {
  uint32_t somme = 0;
  const uint8_t* p = &fb[0][0][0];
  for (int i = 0; i < W * H * 3; i++) somme += p[i];
  // M5Stack : ~1,47 mA par LED blanche à 8 % de luminosité (20/255)
  const float ma = somme / 765.0f * 1.47f * (luminosite / 20.4f) * fondu;
  const float k = fondu * (ma > budgetMa ? budgetMa / ma : 1.0f);
  strip.setBrightness(luminosite);
  for (int y = 0; y < H; y++)
    for (int x = 0; x < W; x++)
      strip.setPixelColor(carte[y][x], fb[y][x][0] * k, fb[y][x][1] * k, fb[y][x][2] * k);
  otaPrendreAffichage();       // jamais pendant une écriture en flash (mise à jour OTA)
  strip.show();
  otaRendreAffichage();
}

// ============================================================================= jeu
Etape etape = REPOS;
uint32_t debutEtape = 0;
char nom1[4], nom2[4];                     // 3 premières lettres affichées
uint8_t s1, s2, dernierButeur, gagnant;    // gagnant : 1 = gauche, 2 = droite
float bx, by, bvx, bvy, bv, p1, p2;
float traineX[4], traineY[4];
float visee2;                              // erreur de visée du bot (le rend battable)
int renvois, rebonds; float vitMax;        // stats de l'échange (contrat MQTT)
const int RH = 5;                          // hauteur des raquettes
const float V0 = 0.30f;                    // vitesse de départ, px par tick
const uint32_t TICK_MS = 16;               // pas de la logique : ~60 Hz

// État de la partie vis-à-vis du serveur
char matchId[64] = "";
bool enMatch = false;        // partie lancée par le serveur (false = partie locale)
bool stopRecu = false;       // le serveur a déjà envoyé stop pour cette partie
uint16_t seq = 0;            // numéro du dernier but publié
uint8_t cible = 7;           // targetScore
uint8_t nbCompte = 5;        // countdown, en secondes
// Salle d'attente (commande lobby)
bool lobbyActif = false, lobbyPret = false;
char lobG[4] = "", lobD[4] = "";
// Manette du téléphone (contrat 2.2, proposé par Mathis) : raquette droite pilotée
// par les commandes pad au lieu du bot quand start contient "remote": "right"
bool manette = false;
int8_t padDir = 0;           // -1 = haut, 0 = arrêt, 1 = bas (confirmé par Mathis)
uint32_t padT = 0;           // dernière commande pad ; arrêt après 400 ms sans rien

void changer(Etape e) {
  etape = e; debutEtape = millis();
  static const char* NOMS[] = {"REPOS", "COMPTE", "JEU", "BUT", "BUT (noms)", "RELANCE", "FIN", "ARRET"};
  Serial.printf("[etape] %s\n", NOMS[e]);
}
bool enJeu() { return etape == COMPTE || etape == JEU || etape == BUT_EXPLOSION || etape == BUT_NOMS || etape == RELANCE; }

void copier3(char* dst, const char* src) {   // 3 premières lettres, en majuscules
  int n = 0;
  for (; src && *src && n < 3; src++) { char c = *src; if (c >= 'a' && c <= 'z') c -= 32; dst[n++] = c; }
  dst[n] = 0;
}
void engager(int vers) {                     // 1 = vers la gauche, 2 = vers la droite
  bx = 11.5f; by = aleaf(8, 15); bv = V0;
  const float a = radians(aleaf(-25, 25));
  bvx = (vers == 1 ? -1 : 1) * bv * cosf(a); bvy = bv * sinf(a);
  for (int i = 0; i < 4; i++) { traineX[i] = bx; traineY[i] = by; }
  visee2 = aleaf(-3, 3);
  renvois = rebonds = 0; vitMax = 1;
}
bool relacheRequis = false;   // les boutons doivent être relâchés avant de compter un abandon
void demarrerPartie(const char* id, const char* gauche, const char* droite) {
  relacheRequis = true;
  if (!id[0]) manette = false;               // partie locale : toujours contre le bot
  strlcpy(matchId, id, sizeof matchId);
  enMatch = id[0] != 0;
  stopRecu = false;
  seq = 0;
  copier3(nom1, gauche);
  copier3(nom2, droite);
  lobbyActif = false;
  viderParticules();
  s1 = s2 = 0; gagnant = 0;
  p1 = p2 = 9.5f;
  engager(random(1, 3));
  changer(COMPTE);
}
// Retour au repos (QR, salle d'attente ou écran d'attente selon ce qu'on sait)
void repos() {
  enMatch = false;
  viderParticules();
  effacer();
  changer(REPOS);
}

// Boutons : actifs à LOW (bouton relié à GND), validés sur 2 lectures identiques
bool hautStable = false, basStable = false, hautPrec = false, basPrec = false;
void lireBoutons() {
  const bool h = digitalRead(PIN_J1_HAUT) == LOW, b = digitalRead(PIN_J1_BAS) == LOW;
  if (h == hautPrec) hautStable = h;
  if (b == basPrec)  basStable = b;
  hautPrec = h; basPrec = b;
}

void rebondRaquette(float dir, float haut) {
  const float rel = constrain((by - (haut + RH / 2.0f)) / (RH / 2.0f + 0.5f), -1.0f, 1.0f);
  bv = min(bv * 1.07f, 0.95f);              // accélère, mais < 1 px/tick
  const float a = radians(rel * 55);
  bvx = dir * bv * cosf(a); bvy = bv * sinf(a);
  renvois++; vitMax = max(vitMax, bv / V0);
  visee2 = aleaf(-3.5f, 3.5f);
}
void marquer(int joueur) {
  joueur == 1 ? s1++ : s2++;
  dernierButeur = joueur;
  // Explosion là où la balle sort + onde de choc dans la couleur du marqueur
  const float ex = joueur == 1 ? W - 1 : 0;
  const RGB c = joueur == 1 ? CYAN : ORANGE;
  explosion(ex, by, c, 45, 16, 6);
  explosion(ex, by, OR_, 15, 9, 6);
  ajouterOnde(ex, by, c, 26);
  ajouterOnde(ex, by, BLANC, 16);
  if (enMatch) {
    // goal : même seq si renvoyé après une coupure (le serveur ignore les doublons)
    char json[EVT_TAILLE];
    snprintf(json, sizeof json,
             "{\"type\":\"goal\",\"matchId\":\"%s\",\"seq\":%u,\"side\":\"%s\","
             "\"rallyHits\":%d,\"bounces\":%d,\"maxSpeed\":%.1f}",
             matchId, (unsigned)++seq, joueur == 1 ? "left" : "right", renvois, rebonds, vitMax);
    reseauEvenement(json);
  }
  Serial.printf("[but] %s marque, %d-%d (renvois %d, rebonds %d, vitesse x%.1f)\n",
                joueur == 1 ? "gauche" : "droite", s1, s2, renvois, rebonds, vitMax);
  changer(BUT_EXPLOSION);
}
// Logique à pas fixe (60 Hz)
void tickJeu() {
  // Joueur de gauche : la raquette avance tant que le bouton est maintenu
  p1 += ((basStable ? 1.0f : 0.0f) - (hautStable ? 1.0f : 0.0f)) * VITESSE_JOUEUR;
  if (manette) {
    // Joueur 2 au téléphone : la raquette s'arrête après 400 ms sans commande pad
    if (millis() - padT > 400) padDir = 0;
    p2 += padDir * VITESSE_JOUEUR;
  } else {
    // Bot (droite) : suit la balle quand elle vient vers lui, avec une erreur de visée
    const float c2 = bvx > 0 ? by - RH / 2.0f + visee2 : 9.5f;
    p2 += constrain(c2 - p2, -0.36f, 0.36f);
  }
  p1 = constrain(p1, 0.0f, (float)(H - RH)); p2 = constrain(p2, 0.0f, (float)(H - RH));

  for (int i = 3; i > 0; i--) { traineX[i] = traineX[i - 1]; traineY[i] = traineY[i - 1]; }
  traineX[0] = bx; traineY[0] = by;
  const float avant = bx;
  bx += bvx; by += bvy;
  if (by < 0)  { by = -by;             bvy = -bvy; rebonds++; }
  if (by >= H) { by = 2 * H - by - 0.01f; bvy = -bvy; rebonds++; }
  if (bvx < 0 && bx < 1 && avant >= 1 && by >= p1 - 0.5f && by < p1 + RH + 0.5f) { bx = 2 - bx; rebondRaquette(+1, p1); }
  if (bvx > 0 && bx >= W - 1 && avant < W - 1 && by >= p2 - 0.5f && by < p2 + RH + 0.5f) { bx = 2 * (W - 1) - bx; rebondRaquette(-1, p2); }
  if (bx < 0)       marquer(2);
  else if (bx >= W) marquer(1);
}

// ============================================================================= commandes du serveur
// Appelée sur le cœur 1, dans loop() : aucune variable partagée avec le réseau.
void traiterCommande(const char* txt) {
  JsonDocument doc;
  if (deserializeJson(doc, txt)) { Serial.printf("[cmd] JSON invalide : %s\n", txt); return; }
  const char* type = doc["type"] | "";
  const char* id = doc["matchId"] | "";
  Serial.printf("[cmd] %s\n", txt);

  if (!strcmp(type, "qr")) {
    if (doc["code"].isNull()) { qrValide = false; return; }   // salle complète ou partie lancée
    qrValide = genererQR(doc["code"] | "");
    // Un code pendant une partie que le serveur n'a pas terminée = il l'a arrêtée
    // (coupure de plus de 90 s) : on abandonne la partie locale et on vide la file.
    if (enMatch && !stopRecu && enJeu()) {
      Serial.println("[cmd] partie arrêtée par le serveur : abandon, file vidée");
      reseauViderEvenements();
      repos();
    }
    return;
  }
  if (!strcmp(type, "lobby")) {
    lobbyActif = !doc["left"].isNull();
    lobbyPret = doc["ready"] | false;
    copier3(lobG, doc["left"] | "");
    copier3(lobD, doc["right"] | "");          // null -> "" -> « ??? »
    return;
  }
  if (!strcmp(type, "start")) {
    if (!id[0]) return;
    cible = constrain((int)(doc["targetScore"] | 7), 1, 99);
    nbCompte = constrain((int)(doc["countdown"] | 5), 1, 9);
    const char* bot = doc["bot"] | "";
    manette = !strcmp(doc["remote"] | "", "right");
    if (manette) Serial.println("[cmd] joueur 2 à la manette du téléphone (pad)");
    else if (strcmp(bot, "right")) Serial.println("[cmd] ni bot ni manette : pas de boutons à droite, le bot joue quand même");
    padDir = 0;
    qrValide = false;
    demarrerPartie(id, doc["left"] | "J1", doc["right"] | "BOT");
    return;
  }
  if (!strcmp(type, "pad")) {                  // QoS 0, toutes les 150 ms tant que le bouton est tenu
    if (manette && enMatch && (!id[0] || !strcmp(id, matchId))) {
      padDir = constrain((int)(doc["dir"] | 0), -1, 1);
      padT = millis();
      // pad_ack (QoS 0) : renvoie n pour que l'appli mesure la latence
      if (!doc["n"].isNull()) {
        char json[128];
        snprintf(json, sizeof json, "{\"type\":\"pad_ack\",\"matchId\":\"%s\",\"n\":%ld}", matchId, (long)(doc["n"] | 0L));
        reseauEvenementRapide(json);
      }
    }
    return;
  }
  // score et stop ne concernent que la partie en cours
  if (!enMatch || strcmp(id, matchId)) return;

  if (!strcmp(type, "score")) {
    // Score officiel. S'il reste des buts à envoyer, notre compteur est plus récent.
    if (reseauEnAttente() == 0 && enJeu()) { s1 = doc["left"] | s1; s2 = doc["right"] | s2; }
    return;
  }
  if (!strcmp(type, "stop")) {
    const char* raison = doc["reason"] | "";
    const char* w = doc["winner"] | "";
    stopRecu = true;
    if (!strcmp(raison, "finished")) {
      gagnant = !strcmp(w, "left") ? 1 : !strcmp(w, "right") ? 2 : 0;
      // Fin pendant l'animation du dernier but : on la laisse aller jusqu'à FIN.
      if (etape == COMPTE || etape == JEU || etape == RELANCE) { viderParticules(); changer(FIN); }
    } else if (!strcmp(raison, "interrupted")) {
      reseauViderEvenements();
      viderParticules();
      changer(ARRET);
    } else {                                    // cancelled
      repos();
    }
  }
}

// ============================================================================= écrans
// Indicateur de connexion : point rouge qui clignote en haut à droite hors ligne
void indicateurReseau(uint32_t t) {
  if (!reseauEnLigne() && (t / 500) % 2) px(W - 1, 0, {120, 0, 0});
}
void ecranAttente(uint32_t t) {
  estomper(170);
  texteArcEnCiel(3, "PONG", 1, t, 1.5f);
  // balle de démo qui rebondit avec traînée colorée
  const float x = 1 + fabsf(fmodf(t * 0.012f, 44.0f) - 22.0f);
  const float y = 12 + fabsf(fmodf(t * 0.007f, 22.0f) - 11.0f) * 0.9f;
  px((int)x, (int)y, BLANC);
  pxAdd((int)x, (int)y + 1, hsv(t * 30, 255, 90));
  // ligne d'horizon qui pulse
  for (int i = 0; i < W; i++) pxAdd(i, 10, hsv(t * 20 + i * 2000, 255, 25 + 20 * sinf(t * 0.004f + i * 0.4f)));
  // État de la connexion, pour savoir où ça bloque sans moniteur série :
  //   WIFI pas de Wi-Fi | NTP heure | MQTT connexion au broker | TLS certificat
  //   MDP mot de passe refusé | ON connecté, en attente du QR du serveur
  static const char* ETATS[] = {"WIFI", "NTP", "MQTT", "TLS", "MDP", "ON"};
  const EtatReseau e = reseauEtat();
  const RGB c = e == NET_OK ? VERT : (e == NET_TLS || e == NET_MDP) ? ROUGE : ORANGE;
  texteCentre(H - 6, ETATS[e], echelle(c, e == NET_OK ? 0.5f : ((t / 500) % 2 ? 0.6f : 0.25f)));
}
// g / d : pseudos (3 lettres) ; d vide -> « ??? » qui clignote ; pret -> « GO! » en bas
void ecranLobby(uint32_t t, const char* g, const char* d, bool pret) {
  effacer();
  texteCentre(1, g, CYAN, 2);
  // séparateur « laser » rose qui pulse avec une étincelle qui le parcourt
  const float pulse = 0.45f + 0.55f * (0.5f + 0.5f * sinf(t * 0.008f));
  for (int x = 0; x < W; x++) { px(x, 11, echelle(ROSE, pulse * 0.6f)); px(x, 12, echelle(ROSE, pulse * 0.6f)); }
  const int sx = (t / 30) % (W + 6) - 3;
  for (int k = 0; k < 3; k++) { pxAdd(sx - k, 11, echelle(BLANC, 1 - k * 0.3f)); pxAdd(sx - k, 12, echelle(BLANC, 1 - k * 0.3f)); }
  if (d[0]) texteCentre(13, d, ORANGE, 2);
  else if ((t / 400) % 2) texteCentre(13, "???", echelle(ORANGE, 0.7f), 2);
  (void)pret;
}
void dessinerTerrain() {
  // score en fond, atténué
  char a[4], b[4];
  snprintf(a, sizeof a, "%d", s1); snprintf(b, sizeof b, "%d", s2);
  texte(W / 2 - 2 - largeurTexte(a, 1), 1, a, echelle(CYAN, 0.22f), 1, true);
  texte(W / 2 + 2, 1, b, echelle(ORANGE, 0.22f), 1, true);
  for (int y = 0; y < H; y += 2) { pxAdd(11, y, {10, 10, 18}); pxAdd(12, y, {10, 10, 18}); }
  // balle de match : le bord du joueur qui peut gagner pulse dans sa couleur
  const uint32_t t = millis();
  const float pm = 0.10f + 0.10f * sinf(t * 0.01f);
  if (s1 == cible - 1) for (int x = 0; x < W / 2; x++) { pxAdd(x, 0, echelle(CYAN, pm)); pxAdd(x, H - 1, echelle(CYAN, pm)); }
  if (s2 == cible - 1) for (int x = W / 2; x < W; x++) { pxAdd(x, 0, echelle(ORANGE, pm)); pxAdd(x, H - 1, echelle(ORANGE, pm)); }
  for (int i = 0; i < RH; i++) {
    px(0, (int)roundf(p1) + i, CYAN);
    px(W - 1, (int)roundf(p2) + i, ORANGE);
  }
  // traînée : plus la balle va vite, plus elle chauffe (blanc -> jaune -> rouge)
  const float chaleur = (bv - V0) / (0.95f - V0);
  for (int i = 3; i >= 1; i--)
    pxAdd((int)traineX[i], (int)traineY[i], echelle({255, (uint8_t)(200 - 150 * chaleur), (uint8_t)(120 * (1 - chaleur))}, 0.5f / i));
  px((int)bx, (int)by, BLANC);
}
// Flèche animée : points qui partent de la balle dans le sens du service
void dessinerFleche(uint32_t ecoule) {
  const float n = sqrtf(bvx * bvx + bvy * bvy);
  const float ux = bvx / n, uy = bvy / n;
  const RGB c = bvx < 0 ? CYAN : ORANGE;            // couleur du joueur qui va recevoir
  for (int i = 1; i <= 6; i++) {
    const float vague = 0.5f + 0.5f * sinf(ecoule * 0.012f - i * 1.1f);
    pxAdd((int)roundf(bx + ux * i * 1.3f), (int)roundf(by + uy * i * 1.3f), echelle(c, 0.15f + 0.85f * vague * (1.0f - i / 8.0f)));
  }
}
void ecranCompte(uint32_t ecoule, float dt) {
  effacer();
  static int dernier = -1;
  const int restant = nbCompte - (int)(ecoule / 1000);
  if (restant != dernier) {                       // onde de choc et explosion seulement au GO
    dernier = restant;
    if (restant <= 0) {
      ajouterOnde(11.5f, 11.5f, BLANC, 18);
      explosion(11.5f, 11.5f, OR_, 40, 14);
    }
  }
  majOndes(dt);
  majParticules(dt);
  if (restant > 0) {
    // chiffre en grand, en fond, puis le terrain avec la balle au centre et la
    // flèche qui montre où elle va partir
    char d[2] = {(char)('0' + restant), 0};
    const float k = 0.35f * (1.0f - (ecoule % 1000) / 1400.0f);
    texte((W - largeurTexte(d, 3)) / 2, 7, d, echelle(hsv(restant * 9000), k), 3, true);
    dessinerTerrain();
    dessinerFleche(ecoule);
  } else {
    texteCentre(7, "GO", BLANC, 2);
  }
}
void ecranButNoms(uint32_t ecoule, float dt) {
  effacer();
  const bool j1 = dernierButeur == 1;
  const char* g = j1 ? nom1 : nom2;
  const char* p = j1 ? nom2 : nom1;
  // marqueur du point : en grand, arc-en-ciel qui ondule + étincelles qui montent
  texteArcEnCiel(1, g, 2, millis(), 1.0f);
  if (random(3) == 0) ajouterParticule(aleaf(1, 22), 11, aleaf(-1, 1), aleaf(-9, -4), 0.6f, hsv(random(65536)));
  majParticules(dt);
  char sc[8]; snprintf(sc, sizeof sc, "%d-%d", s1, s2);
  texteCentre(12, sc, BLANC);
  // celui qui encaisse : petit, rouge, « glitch » (tremble et clignote)
  const int glitch = random(5) == 0 ? (int)random(-2, 3) : 0;
  const float k = random(6) == 0 ? 0.25f : 0.9f;
  texteCentre(18, p, echelle(ROUGE, k), 1, glitch);
  if (random(4) == 0) for (int x = 0; x < W; x++) if (random(3) == 0) pxAdd(x, 18 + random(5), {60, 0, 10});
  (void)ecoule;
}
// Relance après un but : mini compte à rebours 3, 2, 1 et flèche vers celui qui a encaissé
const uint32_t DUREE_RELANCE_MS = 2400;
void ecranRelance(uint32_t ecoule) {
  effacer();
  const int restant = 3 - ecoule / (DUREE_RELANCE_MS / 3);
  char d[2] = {(char)('0' + max(restant, 1)), 0};
  const float k = 0.45f * (1.0f - (ecoule % (DUREE_RELANCE_MS / 3)) / (float)(DUREE_RELANCE_MS / 3) * 0.6f);
  texte((W - largeurTexte(d, 3)) / 2, 7, d, echelle(BLANC, k), 3, true);
  dessinerTerrain();
  dessinerFleche(ecoule);
}
void ecranFin(uint32_t ecoule, float dt) {
  estomper(150);
  const bool j1 = gagnant == 1;
  // feux d'artifice : fusées qui explosent
  static uint32_t prochaineFusee = 0;
  if (millis() >= prochaineFusee) {
    explosion(aleaf(3, 20), aleaf(2, 12), hsv(random(65536)), 30, 11, 5);
    prochaineFusee = millis() + random(250, 600);
  }
  majParticules(dt);
  majOndes(dt);
  texteArcEnCiel(2, j1 ? nom1 : nom2, 2, millis(), 1.2f);
  char sc[8]; snprintf(sc, sizeof sc, "%d-%d", s1, s2);
  const float brille = 0.75f + 0.25f * sinf(millis() * 0.012f);
  texteCentre(14, sc, echelle(OR_, brille), 2);
  // cadre qui défile autour de l'écran
  const int n = 2 * (W + H) - 4, tete = (millis() / 25) % n;
  for (int k = 0; k < 10; k++) {
    int i = (tete - k + n) % n, x, y;
    if (i < W) { x = i; y = 0; }
    else if (i < W + H - 1) { x = W - 1; y = i - W + 1; }
    else if (i < 2 * W + H - 2) { x = W - 1 - (i - (W + H - 1)) - 1; y = H - 1; }
    else { x = 0; y = H - 1 - (i - (2 * W + H - 2)) - 1; }
    pxAdd(x, y, hsv(millis() * 50 + k * 3000, 255, 255 - k * 22));
  }
  (void)ecoule;
}
// Partie arrêtée (fin d'un commun accord dans l'appli, ou abandon sur la borne)
void ecranArret(uint32_t ecoule) {
  effacer();
  const float k = ecoule < 1800 ? 1.0f : max(0.0f, 1.0f - (ecoule - 1800) / 700.0f);
  texteCentre(5, "STOP", echelle(ROUGE, k * ((ecoule / 250) % 2 ? 1.0f : 0.6f)));
  char sc[8]; snprintf(sc, sizeof sc, "%d-%d", s1, s2);
  texteCentre(14, sc, echelle(BLANC, 0.7f * k));
}

// Mise à jour OTA : vérification, barre de progression, résultat
void ecranOta(uint32_t t, EtatOta e) {
  effacer();
  char v[8]; snprintf(v, sizeof v, "V%d", FW_VERSION);
  switch (e) {
    case OTA_VERIF:
      texteCentre(3, "MAJ", BLANC);
      for (int i = 0; i < 3; i++) if ((t / 300) % 4 > (uint32_t)i) px(9 + 3 * i, 12, BLANC);
      texteCentre(17, v, echelle(BLANC, 0.4f));
      break;
    case OTA_TELECHARGE: {
      texteCentre(3, "MAJ", CYAN);
      const int p = otaPourcent();
      const int n = p * (W - 4) / 100;
      for (int x = 0; x < W - 4; x++) { px(2 + x, 11, x < n ? CYAN : RGB{15, 15, 25}); px(2 + x, 12, x < n ? CYAN : RGB{15, 15, 25}); }
      char pc[6]; snprintf(pc, sizeof pc, "%d", p);
      texteCentre(16, pc, echelle(BLANC, 0.6f));
      break;
    }
    case OTA_A_JOUR:    texteCentre(5, "A JOUR", VERT); texteCentre(14, v, echelle(BLANC, 0.5f)); break;
    case OTA_ERREUR:    texteCentre(9, "ERREUR", ROUGE); break;
    case OTA_REDEMARRE: texteCentre(9, "OK", VERT); break;
    default: break;
  }
}

// ============================================================================= boucle
void suivante() {
  switch (etape) {
    case COMPTE:  changer(JEU); break;
    case BUT_EXPLOSION: changer(BUT_NOMS); break;
    case BUT_NOMS:
      viderParticules();
      if (s1 >= cible || s2 >= cible || stopRecu) {
        // Fin locale. Le serveur confirme avec stop (ou plus tard, s'il est hors ligne).
        if (!gagnant) gagnant = s1 > s2 ? 1 : 2;
        Serial.printf("[fin] %d-%d, gagnant %s\n", s1, s2, gagnant == 1 ? nom1 : nom2);
        changer(FIN);
      } else {
        p1 = p2 = 9.5f;                            // raquettes remises au milieu
        engager(dernierButeur == 1 ? 2 : 1);      // engagement vers celui qui a encaissé
        changer(RELANCE);
      }
      break;
    case RELANCE: changer(JEU); break;
    case FIN:     repos(); break;
    case ARRET:   repos(); break;
    default: break;
  }
}

// Les deux boutons maintenus 3 s pendant une partie : abandon
void verifierAbandon() {
  static uint32_t depuis = 0;
  // Après un lancement aux deux boutons, il faut d'abord les relâcher
  if (relacheRequis) { if (!hautStable && !basStable) relacheRequis = false; depuis = 0; return; }
  if (!(hautStable && basStable) || !enJeu()) { depuis = 0; return; }
  if (!depuis) depuis = millis();
  if (millis() - depuis < DUREE_ABANDON_MS) return;
  depuis = 0;
  if (enMatch) {
    // les buts encore en file ne servent plus : seul l'abort compte
    reseauViderEvenements();
    char json[EVT_TAILLE];
    snprintf(json, sizeof json, "{\"type\":\"abort\",\"matchId\":\"%s\"}", matchId);
    reseauEvenement(json);
    Serial.println("[abandon] abort envoyé");
  }
  stopRecu = true;
  viderParticules();
  changer(ARRET);
}

void setup() {
  Serial.begin(115200);
  delay(300);
  Serial.printf("\n=== Borne Pong %s ===\n", BORNE_ID);
  strip.begin();
  construireCarte();
  // Écran de démarrage : version du firmware (visible après une mise à jour OTA)
  effacer();
  texteCentre(4, "PONG", CYAN);
  char v[8]; snprintf(v, sizeof v, "V%d", FW_VERSION);
  texteCentre(13, v, VERT);
  afficher(LUM_NORMALE);
  delay(2000);
  pinMode(PIN_J1_HAUT, INPUT_PULLUP);
  pinMode(PIN_J1_BAS, INPUT_PULLUP);
  randomSeed(esp_random());
  btStop();                               // Bluetooth inutilisé : coupé (surface d'attaque réduite)
  Serial.printf("[borne] firmware version %d\n", FW_VERSION);
  prefs.begin("borne", false);
  qrNiveau = min<int>(prefs.getUChar("qrNiveau", 4), sizeof NIVEAUX_QR - 1);
  qrInverse = prefs.getBool("qrInverse", false);
  Serial.printf("[qr] luminosité %d/255, %s\n", NIVEAUX_QR[qrNiveau], qrInverse ? "inversé" : "normal (fond allumé)");
  otaPreparer();
  otaVerifierDemarrage();                 // version en essai après une mise à jour ?
  reseauDemarrer();                       // tâche réseau sur le cœur 0
  changer(REPOS);
}

void loop() {
  static uint32_t dernier = millis(), accu = 0;
  const uint32_t maintenant = millis();
  const uint32_t ecart = maintenant - dernier;
  dernier = maintenant;
  const float dt = min(0.05f, ecart / 1000.0f);

  // 1. commandes reçues par la tâche réseau (au plus quelques-unes par image)
  static char cmd[CMD_TAILLE];
  for (int i = 0; i < 4 && reseauCommande(cmd, sizeof cmd); i++) traiterCommande(cmd);

  // 2. boutons (et leur état à l'image précédente, pour détecter un appui)
  static bool hautAvant = false, basAvant = false;
  hautAvant = hautStable; basAvant = basStable;
  lireBoutons();
  // Appuis courts (relâchés en moins d'1 s) et appui long sur HAUT (4 s) au repos
  static uint32_t hautDepuis = 0, basDepuis = 0;
  static bool longFait = false;
  if (hautStable && !hautAvant) { hautDepuis = maintenant; longFait = false; }
  if (basStable && !basAvant) basDepuis = maintenant;
  const bool relacheCourtHaut = !hautStable && hautAvant && maintenant - hautDepuis < 1000;
  const bool relacheCourtBas = !basStable && basAvant && maintenant - basDepuis < 1000;
  if (etape == REPOS && reseauEnLigne() && hautStable && !basStable && !longFait && maintenant - hautDepuis > 4000) {
    longFait = true;
    Serial.println("[ota] vérification demandée (HAUT maintenu 4 s)");
    otaDemanderVerif();
  }
  // Une mise à jour ne peut se faire qu'au repos, jamais en pleine partie
  otaJeuLibre(etape == REPOS);
  otaSurveillerEssai();                   // version en essai qui ne joint pas le serveur -> retour arrière

  // résumé de la connexion toutes les 10 s sur le moniteur série
  static uint32_t journal = 0;
  if (maintenant - journal > 10000) { journal = maintenant; reseauJournal(); }
  verifierAbandon();

  // 3. étape courante
  // Une commande traitée plus haut (start, stop…) a pu changer d'étape APRÈS la lecture de
  // « maintenant » : debutEtape est alors un peu dans le futur. Sans cette garde, la
  // soustraction non signée donnait un temps énorme et l'étape se terminait aussitôt
  // (compte à rebours sauté en ligne, animation de fin et écran STOP écourtés).
  const uint32_t ecoule = (int32_t)(maintenant - debutEtape) > 0 ? maintenant - debutEtape : 0;
  uint8_t lum = LUM_NORMALE;
  bool qrAffiche = false;
  bool indicateur = true;
  const EtatOta ota = otaEtat();

  // Partie solo sans téléphone : au repos, les deux boutons maintenus 3 s
  // (pas pendant qu'un joueur attend dans la salle : il a déjà scanné le QR)
  static uint32_t deuxDepuis = 0;
  if (etape == REPOS && ota == OTA_RIEN && hautStable && basStable && !(lobbyActif && reseauEnLigne())) {
    if (!deuxDepuis) deuxDepuis = maintenant;
    if (maintenant - deuxDepuis >= DUREE_SOLO_MS) {
      deuxDepuis = 0;
      Serial.println("[local] partie solo contre le bot (deux boutons 3 s), non enregistrée");
      cible = 7; nbCompte = 5;
      demarrerPartie("", PSEUDO_LOCAL, "BOT");
    }
  } else {
    deuxDepuis = 0;
  }

  switch (etape) {
    case REPOS:
      if (ota != OTA_RIEN) {
        ecranOta(maintenant, ota);           // mise à jour en cours : rien d'autre
      } else if (qrValide && reseauEnLigne()) {   // hors ligne, un scan ne servirait à rien
        // Réglage du QR en direct (appui court, au relâchement) : HAUT = luminosité, BAS = inverser
        if (relacheCourtHaut) {
          qrNiveau = (qrNiveau + 1) % sizeof NIVEAUX_QR;
          prefs.putUChar("qrNiveau", qrNiveau);
          Serial.printf("[qr] luminosité %d/255\n", NIVEAUX_QR[qrNiveau]);
        }
        if (relacheCourtBas) {
          qrInverse = !qrInverse;
          prefs.putBool("qrInverse", qrInverse);
          Serial.printf("[qr] %s\n", qrInverse ? "inversé (modules allumés)" : "normal (fond allumé)");
        }
        // QR du serveur ; si un joueur attend déjà, « NAT VS ??? » 2 s toutes les 8 s
        if (lobbyActif && (maintenant % 8000) >= 6000) ecranLobby(maintenant, lobG, lobD, lobbyPret);
        else { dessinerQR(); lum = NIVEAUX_QR[qrNiveau]; indicateur = false; qrAffiche = true; }
      } else if (lobbyActif && reseauEnLigne()) {
        // Salle d'attente : seulement en ligne. Si le réseau tombe alors qu'un joueur
        // attendait, on revient à l'écran d'attente, où un bouton lance la partie locale.
        ecranLobby(maintenant, lobG, lobD, lobbyPret);   // salle complète (ex. contre le bot)
      } else {
        ecranAttente(maintenant);
        // Pas de QR : borne hors ligne -> un bouton lance une partie locale de secours
        if (!reseauEnLigne() && ecoule > 800 && (hautStable || basStable)) {
          Serial.println("[local] partie locale contre le bot (hors ligne, rien n'est envoyé)");
          cible = 7; nbCompte = 5;
          demarrerPartie("", PSEUDO_LOCAL, "BOT");
        }
      }
      break;
    case COMPTE:  ecranCompte(ecoule, dt); if (ecoule > nbCompte * 1000u + 700) suivante(); break;
    case JEU: {
      accu += ecart;
      int pas = 0;
      while (accu >= TICK_MS && pas < 4 && etape == JEU) { tickJeu(); accu -= TICK_MS; pas++; }
      if (pas == 4) accu = 0;
      if (etape != JEU) break;
      estomper(90);
      dessinerTerrain();
      majParticules(dt);
      break;
    }
    case BUT_EXPLOSION: {
      // la balle disparaît, l'explosion et l'onde de choc se déploient, l'écran flashe
      estomper(140);
      dessinerTerrain();
      if (ecoule < 90) for (int y = 0; y < H; y++) for (int x = 0; x < W; x++)
        pxAdd(x, y, echelle(dernierButeur == 1 ? CYAN : ORANGE, 0.35f));
      majOndes(dt);
      majParticules(dt);
      if (ecoule > 900) suivante();
      break;
    }
    case BUT_NOMS: ecranButNoms(ecoule, dt); if (ecoule > 1800) suivante(); break;
    case RELANCE:  ecranRelance(ecoule);     if (ecoule > DUREE_RELANCE_MS) suivante(); break;
    case FIN:      ecranFin(ecoule, dt);     if (ecoule > 7000) suivante(); break;
    case ARRET:    ecranArret(ecoule);       if (ecoule > 2500) suivante(); break;
  }
  if (etape != JEU) accu = 0;
  if (indicateur) indicateurReseau(maintenant);
  // Jauge du lancement solo : la dernière ligne se remplit pendant les 3 s
  if (deuxDepuis && etape == REPOS) {
    const int n = (int)((maintenant - deuxDepuis) * W / DUREE_SOLO_MS);
    for (int x = 0; x < W; x++) px(x, H - 1, x < n ? ORANGE : RGB{0, 0, 0});
  }
  const float fondu = (etape == REPOS && !qrValide) ? min(1.0f, ecoule / 400.0f) : 1.0f;
  budgetMa = qrAffiche ? BUDGET_QR_MA : BUDGET_MA;
  // Pendant un téléchargement OTA : 10 images/s suffisent, la flash a la priorité
  static uint32_t derniereImage = 0;
  if (ota == OTA_TELECHARGE && maintenant - derniereImage < 100) return;
  derniereImage = maintenant;
  afficher(lum, fondu);
}
