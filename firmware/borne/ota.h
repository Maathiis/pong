// =============================================================================
//  ota.h — Mise à jour du firmware « par les airs » (OTA), signée
//
//  Au lieu de rebrancher l'ESP32 en USB, la borne télécharge le nouveau
//  firmware sur le VPS (HTTPS) et l'installe elle-même. Elle ne l'installe
//  que s'il porte une signature valide faite avec la clé privée de Nathan :
//  un firmware modifié ou fabriqué par quelqu'un d'autre est refusé, même s'il
//  est servi par le bon serveur. Détail : ota.cpp et outils-ota/LISEZMOI.md.
//
//  Quand : au démarrage, toutes les 6 h quand la borne est au repos, ou à la
//  demande (bouton HAUT maintenu 4 s sur l'écran d'attente ou le QR).
//  Jamais pendant une partie.
// =============================================================================
#pragma once
#include <Arduino.h>

enum EtatOta { OTA_RIEN, OTA_VERIF, OTA_TELECHARGE, OTA_A_JOUR, OTA_ERREUR, OTA_REDEMARRE };

// --- côté jeu (cœur 1)
void otaDemanderVerif();             // vérifier tout de suite (bouton)
void otaJeuLibre(bool libre);        // true quand une mise à jour ne gênerait personne
EtatOta otaEtat();                   // ce qu'il faut afficher (OTA_RIEN = rien)
int otaPourcent();                   // progression du téléchargement, 0 à 100

// Écrire en flash bloque brièvement les interruptions sur les DEUX cœurs : si ça
// tombe pendant l'envoi des données aux LED, l'image est corrompue (LED au hasard).
// Le jeu prend ce verrou autour de strip.show(), l'OTA autour de chaque écriture.
void otaPreparer();                  // à appeler dans setup(), avant reseauDemarrer()
void otaPrendreAffichage();
void otaRendreAffichage();

// Retour arrière automatique : une version tout juste installée est « en essai ».
// Elle doit joindre le serveur MQTT en moins de DELAI_ESSAI_MS ; sinon (ou si elle
// plante et redémarre avant), le bootloader revient à la version précédente.
void otaVerifierDemarrage();         // dans setup() : version en essai ou validée ?
void otaConfirmerSiEnEssai();        // tâche réseau, à la connexion MQTT réussie
void otaSurveillerEssai();           // loop() : délai dépassé -> retour arrière

// --- côté réseau (cœur 0, tâche réseau)
bool otaDoitVerifier();              // une vérification est due et le jeu est libre
void otaExecuter();                  // vérifie, télécharge, installe, redémarre (bloquant)

// Vérifie une signature ECDSA P-256 (SHA-256, encodée en base64) avec la clé publique
// de config.h. Exposée pour les tests.
bool otaVerifierSignature(const char* message, const char* signatureBase64);
