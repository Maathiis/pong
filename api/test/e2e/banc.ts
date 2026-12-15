import { Logger } from '@nestjs/common';
import type { NestExpressApplication } from '@nestjs/platform-express';
import type { AddressInfo } from 'node:net';
import mqtt, { type MqttClient } from 'mqtt';
import { io, type Socket } from 'socket.io-client';
import { createApp } from '../../src/setup.js';

type Json = Record<string, any>;

/** Attend qu'une condition devienne vraie, et dit laquelle si elle ne l'est jamais. */
export async function until<T>(
  what: string,
  check: () => T | Promise<T>,
  timeoutMs = 8000,
): Promise<NonNullable<T>> {
  const end = Date.now() + timeoutMs;
  while (Date.now() < end) {
    const value = await check();
    if (value) return value;
    await new Promise((done) => setTimeout(done, 25));
  }
  throw new Error(`Toujours pas après ${timeoutMs} ms : ${what}`);
}

export const pause = (delayMs: number) =>
  new Promise((done) => setTimeout(done, delayMs));

/** Une vraie API (HTTP + Socket.IO + MQTT) sur un port libre. */
export class Api {
  private constructor(
    private readonly app: NestExpressApplication,
    readonly url: string,
  ) {}

  static async start() {
    Logger.overrideLogger(['error', 'warn']);
    const app = await createApp();
    await app.listen(0, '127.0.0.1');
    const { port } = app.getHttpServer().address() as AddressInfo;
    const api = new Api(app, `http://127.0.0.1:${port}`);
    await until('API reliée au broker', async () => {
      const { body } = await api.call('GET', '/health');
      return body.broker === 'up';
    });
    return api;
  }

  stop() {
    return this.app.close();
  }

  async call(
    method: string,
    path: string,
    options: { token?: string; body?: Json; headers?: Record<string, string> } = {},
  ): Promise<{ status: number; body: Json; headers: Headers }> {
    const res = await fetch(`${this.url}/api${path}`, {
      method,
      headers: {
        'content-type': 'application/json',
        ...(options.token ? { authorization: `Bearer ${options.token}` } : {}),
        ...options.headers,
      },
      body: options.body && JSON.stringify(options.body),
    });
    const text = await res.text();
    return {
      status: res.status,
      body: text ? (JSON.parse(text) as Json) : {},
      headers: res.headers,
    };
  }
}

let players = 0;

/** Un joueur : un compte et un téléphone connecté en temps réel. */
export class Player {
  readonly received: { event: string; data: Json }[] = [];

  private constructor(
    private readonly api: Api,
    readonly pseudo: string,
    readonly id: string,
    readonly token: string,
    readonly socket: Socket,
  ) {}

  static async create(api: Api) {
    players += 1;
    const pseudo = `J${process.pid % 10_000}${players}`.slice(0, 8);
    const { status, body } = await api.call('POST', '/auth/register', {
      body: { pseudo, password: 'motdepasse', consent: true },
      headers: newAddress(), // sinon la limite « 5 inscriptions par minute » bloquerait le banc
    });
    if (status !== 201) throw new Error(`Inscription refusée : ${JSON.stringify(body)}`);
    const socket = io(api.url, {
      auth: { token: body.token },
      transports: ['websocket'],
    });
    const player = new Player(api, pseudo, body.user.id, body.token, socket);
    socket.onAny((event: string, data: Json) => player.received.push({ event, data }));
    await until('téléphone connecté', () => player.last('broker:status'));
    return player;
  }

  last(event: string): Json | undefined {
    return this.received.findLast((item) => item.event === event)?.data;
  }

  call(method: string, path: string, body?: Json) {
    return this.api.call(method, path, { token: this.token, body });
  }

  join(code: string) {
    return this.call('POST', '/matches/join', { code });
  }

  close() {
    this.socket.disconnect();
  }
}

let addresses = 0;
/** Adresse IP inventée : l'API fait confiance à X-Forwarded-For venant du réseau local, comme derrière Caddy. */
export function newAddress() {
  addresses += 1;
  return { 'x-forwarded-for': `203.0.113.${addresses}` };
}

/** Une fausse borne qui suit docs/CONTRAT-BORNE.md : Last Will, statut retenu, commandes, événements. */
export class Borne {
  readonly commands: Json[] = [];
  private client: MqttClient;

  constructor(readonly id = 'borne-01') {}

  async powerOn() {
    this.client = mqtt.connect(process.env.MQTT_URL!, {
      clientId: this.id,
      username: this.id,
      password: `test-${this.id}`,
      keepalive: 15,
      reconnectPeriod: 1000, // comme le firmware : première tentative au bout de 1 s
      will: { topic: this.topic('status'), payload: Buffer.from('offline'), qos: 1, retain: true },
    });
    this.client.on('message', (_topic, payload) =>
      this.commands.push(JSON.parse(payload.toString()) as Json),
    );
    this.client.on('connect', () => {
      this.client.subscribe(this.topic('commands'), { qos: 1 });
      this.client.publish(this.topic('status'), 'online', { qos: 1, retain: true });
    });
    await until(`${this.id} connectée`, () => this.client.connected);
  }

  /** Coupe la connexion sans prévenir, comme une prise arrachée : c'est le broker qui publie « offline ». */
  unplug() {
    this.client.options.reconnectPeriod = 0;
    this.client.stream.destroy();
  }

  async powerOff() {
    await this.client.endAsync(true);
  }

  last(type: string): Json | undefined {
    return this.commands.findLast((command) => command.type === type);
  }

  /** Le QR code affiché en ce moment, différent de `previous`. */
  code(previous?: string) {
    return until('nouveau QR code', () => {
      const code = this.last('qr')?.code as string | null | undefined;
      return code && code !== previous ? code : null;
    });
  }

  send(event: Json, qos: 0 | 1 = 1) {
    return this.client.publishAsync(this.topic('events'), JSON.stringify(event), { qos });
  }

  goal(matchId: string, seq: number, side: 'left' | 'right') {
    return this.send({ type: 'goal', matchId, seq, side, rallyHits: 4, bounces: 2, maxSpeed: 1.4 });
  }

  private topic(kind: string) {
    return `pong/bornes/${this.id}/${kind}`;
  }
}

/** Deux joueurs scannent, se disent prêts, et la borne reçoit le départ. */
export async function launch(borne: Borne, left: Player, right: Player) {
  const first = await borne.code();
  await left.join(first);
  const { body } = await right.join(await borne.code(first));
  const matchId = body.id as string;
  await left.call('POST', `/matches/${matchId}/start`);
  await right.call('POST', `/matches/${matchId}/start`);
  await until('départ reçu par la borne', () => borne.last('start')?.matchId === matchId);
  return matchId;
}
