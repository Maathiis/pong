// =============================================================================
//  reseau.h — Interface entre le jeu (cœur 1) et la tâche réseau (cœur 0)
//  Le jeu ne touche jamais au Wi-Fi ni à MQTT directement : il lit des
//  commandes dans une file et dépose ses événements dans une autre.
// =============================================================================
#pragma once
#include <Arduino.h>

#define CMD_TAILLE 512     // taille max d'une commande JSON reçue
#define EVT_TAILLE 256     // taille max d'un événement JSON envoyé
#define EVT_MAX    24      // buts gardés hors ligne (une partie en 7 points en fait 13 au plus)

void reseauDemarrer();                           // lance la tâche réseau (cœur 0)
bool reseauEnLigne();                            // connecté au broker et abonné
// Où en est la connexion (affiché sur la matrice quand il n'y a pas de QR)
enum EtatReseau { NET_WIFI, NET_HEURE, NET_MQTT, NET_TLS, NET_MDP, NET_OK };
EtatReseau reseauEtat();
void reseauJournal();                            // résumé de la connexion sur le port série
bool reseauCommande(char* dst, size_t taille);   // prend la commande suivante (false si aucune)
void reseauEvenement(const char* json);          // met un événement en file (envoyé en QoS 1)
void reseauEvenementRapide(const char* json);    // QoS 0, jamais gardé hors ligne (pad_ack)
void reseauViderEvenements();                    // oublie les événements pas encore envoyés
int  reseauEnAttente();                          // nombre d'événements pas encore acquittés
