// =============================================================================
//  borne_types.h — Types et prototypes de borne.ino
//  L'IDE Arduino ajoute ses propres déclarations de fonctions EN HAUT du .ino,
//  avant les types : il faut donc définir les types ici, dans un .h inclus
//  tout en haut, et déclarer ici les fonctions qui ont des valeurs par défaut.
// =============================================================================
#pragma once
#include <Arduino.h>

struct Module    { uint8_t gx, gy, rot; bool miroir; };
struct RGB       { uint8_t r, g, b; };
struct Particule { float x, y, vx, vy, vie, vieMax, gravite; RGB c; };
struct Onde      { float cx, cy, r, v, vie; RGB c; };
// REPOS = QR du serveur, salle d'attente ou écran d'attente (selon ce qu'on sait)
enum Etape { REPOS, COMPTE, JEU, BUT_EXPLOSION, BUT_NOMS, RELANCE, FIN, ARRET };

RGB  hsv(uint16_t h, uint8_t s = 255, uint8_t v = 255);
void caractere(int x, int y, char c, RGB coul, int k, bool add = false);
void texte(int x, int y, const char* s, RGB c, int k = 1, bool add = false);
void texteCentre(int y, const char* s, RGB c, int k = 1, int decalX = 0);
void ajouterParticule(float x, float y, float vx, float vy, float vie, RGB c, float gravite = 0);
void explosion(float x, float y, RGB c, int n, float vitesse, float gravite = 0);
void ajouterOnde(float cx, float cy, RGB c, float v = 22);
void afficher(uint8_t luminosite, float fondu = 1.0f);
