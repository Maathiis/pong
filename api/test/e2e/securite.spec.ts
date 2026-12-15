import mqtt from 'mqtt';
import { io } from 'socket.io-client';
import { afterAll, beforeAll, describe, expect, it } from 'vitest';
import { Api, Borne, newAddress, pause, Player, until } from './banc.js';

let api: Api;
beforeAll(async () => {
  api = await Api.start();
});
afterAll(() => api.stop());

describe('Comptes', () => {
  it("n'expose jamais le mot de passe, même haché", async () => {
    const { body } = await api.call('POST', '/auth/register', {
      body: { pseudo: 'HACHE', password: 'motdepasse', consent: true },
      headers: newAddress(),
    });
    expect(body.user.pseudo).toBe('HACHE');
    expect(JSON.stringify(body)).not.toMatch(/password|\$2[aby]\$/i);
  });

  it('refuse un pseudo déjà pris et le pseudo réservé BOT', async () => {
    for (const pseudo of ['HACHE', 'BOT']) {
      const { status } = await api.call('POST', '/auth/register', {
        body: { pseudo, password: 'motdepasse', consent: true },
        headers: newAddress(),
      });
      expect(status).toBe(409);
    }
  });

  it('R1 : bloque un pseudo après 5 échecs, même avec le bon mot de passe et depuis une autre adresse', async () => {
    const login = (password: string) =>
      api.call('POST', '/auth/login', { body: { pseudo: 'HACHE', password }, headers: newAddress() });
    expect((await login('motdepasse')).status).toBe(200);
    for (let attempt = 0; attempt < 5; attempt++) expect((await login('mauvais')).status).toBe(401);
    expect((await login('motdepasse')).status).toBe(429);
  });

  it('R1 : refuse la 6e inscription par minute depuis la même adresse', async () => {
    const headers = newAddress();
    const statuses: number[] = [];
    for (let attempt = 0; attempt < 6; attempt++) {
      const { status } = await api.call('POST', '/auth/register', {
        body: { pseudo: `SPAM${attempt}`, password: 'motdepasse', consent: true },
        headers,
      });
      statuses.push(status);
    }
    expect(statuses).toEqual([201, 201, 201, 201, 201, 429]);
  });

  it('R2 : la déconnexion révoque le jeton', async () => {
    const player = await Player.create(api);
    expect((await player.call('GET', '/me')).status).toBe(200);
    expect((await player.call('POST', '/auth/logout')).status).toBe(204);
    expect((await player.call('GET', '/me')).status).toBe(401);
    player.close();
  });

  it('RGPD : supprimer son compte le fait vraiment disparaître', async () => {
    const player = await Player.create(api);
    expect((await player.call('DELETE', '/me')).status).toBe(204);
    expect((await player.call('GET', '/me')).status).toBe(401);
    const { status } = await api.call('POST', '/auth/login', {
      body: { pseudo: player.pseudo, password: 'motdepasse' },
      headers: newAddress(),
    });
    expect(status).toBe(401);
    player.close();
  });
});

describe('Accès', () => {
  it.each(['/me', '/me/stats', '/bornes', '/matches/current'])('refuse %s sans jeton', async (path) => {
    expect((await api.call('GET', path)).status).toBe(401);
  });

  it('ferme une connexion temps réel sans jeton valable', async () => {
    const socket = io(api.url, { auth: { token: 'faux' }, transports: ['websocket'], reconnection: false });
    await new Promise((done) => socket.once('disconnect', done));
    expect(socket.connected).toBe(false);
  });

  it("R3 et R4 : pas d'accès pour un site tiers, pas de framework annoncé", async () => {
    const { headers } = await api.call('GET', '/health', { headers: { origin: 'https://pirate.fr' } });
    expect(headers.get('access-control-allow-origin')).toBeNull();
    expect(headers.get('x-powered-by')).toBeNull();
  });
});

describe('Broker, avec les droits de production (deploy/mosquitto/acl)', () => {
  const refused = (options: mqtt.IClientOptions) =>
    new Promise<string>((done, fail) => {
      const client = mqtt.connect(process.env.MQTT_URL!, { ...options, reconnectPeriod: 0 });
      client.once('connect', () => {
        client.end();
        fail(new Error('connexion acceptée'));
      });
      client.once('error', (error) => {
        client.end();
        done(error.message);
      });
    });

  it('refuse une connexion anonyme ou un mauvais mot de passe', async () => {
    expect(await refused({})).toMatch(/not authorized/i);
    expect(await refused({ username: 'borne-01', password: 'faux' })).toMatch(/not authorized/i);
  });

  it('une borne piratée ne peut ni écouter ni imiter une autre borne', async () => {
    const borne = new Borne('borne-01');
    await borne.powerOn();
    await borne.code();

    const spied: string[] = [];
    const pirate = mqtt.connect(process.env.MQTT_URL!, {
      clientId: 'borne-02',
      username: 'borne-02',
      password: 'test-borne-02',
    });
    pirate.on('message', (topic) => spied.push(topic));
    await until('borne-02 connectée', () => pirate.connected);
    await pirate.subscribeAsync(['pong/#', 'pong/bornes/borne-01/commands'], { qos: 1 }).catch(() => undefined);
    await pirate.publishAsync('pong/bornes/borne-01/status', 'offline', { qos: 1, retain: true });
    // Témoin : son propre statut passe. S'il est arrivé, le faux message d'avant aurait dû arriver aussi.
    await pirate.publishAsync('pong/bornes/borne-02/status', 'online', { qos: 1, retain: true });

    const player = await Player.create(api);
    const list = await until('borne-02 vue par l’API', async () => {
      const bornes = (await player.call('GET', '/bornes')).body as unknown as { id: string; online: boolean }[];
      return bornes.some((item) => item.id === 'borne-02' && item.online) ? bornes : null;
    });
    expect(list.find((item) => item.id === 'borne-01')?.online).toBe(true);

    // Une commande part vers borne-01 (elle la reçoit), borne-02 ne doit rien voir passer.
    const before = borne.commands.length;
    await player.join(await borne.code());
    await until('commande reçue par borne-01', () => borne.commands.length > before);
    await pause(300);
    expect(spied.filter((topic) => topic.includes('borne-01'))).toEqual([]);

    await player.call('POST', `/matches/${(await player.call('GET', '/matches/current')).body.id}/leave`);
    await pirate.endAsync();
    await borne.powerOff();
    await until('borne éteinte', () => player.last('borne:status')?.online === false);
    player.close();
  });
});
