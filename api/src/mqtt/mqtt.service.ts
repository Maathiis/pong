import { Injectable, Logger, OnModuleDestroy, OnModuleInit } from '@nestjs/common';
import mqtt, { type MqttClient } from 'mqtt';

/** Préfixe commun de toutes les topics. Voir docs/CONTRAT-BORNE.md. */
export const TOPIC_ROOT = 'pong/bornes';

export type BorneStatusHandler = (borneId: string, online: boolean) => unknown;
export type BrokerHandler = (online: boolean) => unknown;
export type BorneEventHandler = (borneId: string, event: Record<string, unknown>) => unknown;

@Injectable()
export class MqttService implements OnModuleInit, OnModuleDestroy {
  private readonly logger = new Logger('Mqtt');
  private client: MqttClient;
  private readonly statusHandlers: BorneStatusHandler[] = [];
  private readonly eventHandlers: BorneEventHandler[] = [];
  private readonly brokerHandlers: BrokerHandler[] = [];
  /** null tant que la première tentative de connexion n'a pas abouti ou échoué. */
  private brokerOnline: boolean | null = null;

  onModuleInit() {
    const url = process.env.MQTT_URL ?? 'mqtt://localhost:1883';
    this.client = mqtt.connect(url, {
      // Session persistante (identifiant fixe + clean: false) : le broker garde les buts reçus pendant que l'API
      // est absente. Sinon, après une panne, une borne reconnectée avant l'API renverrait ses buts dans le vide.
      clientId: 'pong-api',
      clean: false,
      reconnectPeriod: 2000,
      // Un broker figé (sans fermeture TCP) est ainsi repéré en moins de 30 s au lieu de 90 s.
      keepalive: 15,
      // Pas de file d'attente pour le QoS 0 (commandes de manette) : pendant une coupure avec le broker,
      // elles seraient toutes envoyées d'un coup à la reconnexion, et la raquette bougerait toute seule.
      queueQoSZero: false,
      // En prod, le broker refuse les connexions anonymes (voir deploy/mosquitto).
      username: process.env.MQTT_USERNAME || undefined,
      password: process.env.MQTT_PASSWORD || undefined,
    });
    this.client.on('connect', () => {
      this.logger.log(`Connecté au broker ${url}`);
      this.client.subscribe([`${TOPIC_ROOT}/+/status`, `${TOPIC_ROOT}/+/events`], { qos: 1 });
      this.setBroker(true);
    });
    // Émis à la coupure, puis à chaque tentative ratée : setBroker ne retient que les changements.
    this.client.on('close', this.onClose);
    this.client.on('error', (err) => this.logger.warn(`Erreur MQTT : ${err.message}`));
    this.client.on('message', (topic, payload) => void this.dispatch(topic, payload.toString()));
  }

  async onModuleDestroy() {
    this.client?.off('close', this.onClose); // arrêt voulu : ce n'est pas une panne
    await this.client?.endAsync();
  }

  /** Vrai si l'API est reliée au broker. Sans lui, le statut « en ligne » des bornes n'est plus fiable. */
  get connected() {
    return this.brokerOnline === true;
  }

  onBroker(handler: BrokerHandler) {
    this.brokerHandlers.push(handler);
  }

  onStatus(handler: BorneStatusHandler) {
    this.statusHandlers.push(handler);
  }

  onEvent(handler: BorneEventHandler) {
    this.eventHandlers.push(handler);
  }

  /** Envoie une commande à une borne (topic pong/bornes/<id>/commands). */
  command(borneId: string, message: Record<string, unknown>, qos: 0 | 1 = 1) {
    this.client.publish(`${TOPIC_ROOT}/${borneId}/commands`, JSON.stringify(message), { qos });
  }

  private readonly onClose = () => this.setBroker(false);

  private setBroker(online: boolean) {
    if (this.brokerOnline === online) return;
    this.brokerOnline = online;
    if (!online) this.logger.warn('Broker en panne ou injoignable, nouvelle tentative toutes les 2 s');
    for (const handler of this.brokerHandlers) handler(online);
  }

  private async dispatch(topic: string, payload: string) {
    const [, , borneId, kind] = topic.split('/');
    if (!borneId || !/^[\w-]{1,32}$/.test(borneId)) return;
    try {
      if (kind === 'status') {
        const value = payload.trim().toLowerCase();
        if (value !== 'online' && value !== 'offline') {
          this.logger.warn(`Statut inconnu de ${borneId} : « ${payload} »`);
          return;
        }
        for (const h of this.statusHandlers) await h(borneId, value === 'online');
      } else if (kind === 'events') {
        let event: unknown;
        try {
          event = JSON.parse(payload);
        } catch {
          this.logger.warn(`JSON invalide reçu de ${borneId} : ${payload}`);
          return;
        }
        if (!event || typeof event !== 'object') return;
        for (const h of this.eventHandlers) await h(borneId, event as Record<string, unknown>);
      }
    } catch (err) {
      this.logger.error(`Erreur en traitant ${topic} : ${(err as Error).message}`, (err as Error).stack);
    }
  }
}
