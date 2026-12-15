import { afterAll, afterEach, beforeAll, beforeEach, describe, expect, it } from 'vitest';
import { Api, Borne, launch, pause, Player, until } from './banc.js';
import { compose } from './compose.js';

let api: Api;
let borne: Borne;
let left: Player;
let right: Player;

beforeAll(async () => {
  api = await Api.start();
});
afterAll(() => api.stop());

beforeEach(async () => {
  borne = new Borne();
  await borne.powerOn();
  [left, right] = await Promise.all([Player.create(api), Player.create(api)]);
});
afterEach(async () => {
  // Chaque test rend la borne libre, même s'il a échoué en pleine partie.
  const { body: open } = await left.call('GET', '/matches/current');
  if (open.id) await borne.send({ type: 'abort', matchId: open.id });
  await until('partie fermée', async () => !(await left.call('GET', '/matches/current')).body.id);
  await borne.powerOff();
  await until('borne éteinte', () => left.last('borne:status')?.online === false);
  left.close();
  right.close();
});

const scoreOf = async (matchId: string) => (await left.call('GET', `/matches/${matchId}`)).body;

describe('Partie à deux joueurs', () => {
  it('se joue du scan du QR code à la victoire', async () => {
    await left.call('PATCH', '/me/settings', { alertMatchPoint: true }); // alerte désactivée par défaut
    const first = await borne.code();
    const { body: lobby } = await left.join(first);
    expect(lobby).toMatchObject({ status: 'WAITING', left: { pseudo: left.pseudo }, right: null });

    const second = await borne.code(first);
    expect((await right.join(first)).status).toBe(404); // une photo de l'ancien QR ne sert plus à rien
    const { body: room } = await right.join(second);
    expect(room).toMatchObject({ status: 'READY', remote: 'right' });
    await until('QR code effacé', () => borne.last('qr')?.code === null);

    const matchId = room.id as string;
    const { body: alone } = await left.call('POST', `/matches/${matchId}/start`);
    expect(alone.status).toBe('READY'); // un seul joueur prêt ne suffit pas
    const { body: launched } = await right.call('POST', `/matches/${matchId}/start`);
    expect(launched.status).toBe('COUNTDOWN');
    await until('départ', () => borne.last('start'));
    expect(borne.last('start')).toMatchObject({
      matchId,
      left: left.pseudo,
      right: right.pseudo,
      targetScore: 3,
      remote: 'right',
    });

    await borne.goal(matchId, 1, 'left');
    await borne.goal(matchId, 1, 'left'); // doublon QoS 1 : ne compte pas
    await borne.goal(matchId, 2, 'right');
    await borne.goal(matchId, 3, 'left');
    await until('balle de match', () => left.last('alert')?.kind === 'match_point');
    expect((await scoreOf(matchId)).score).toEqual({ left: 2, right: 1 });
    expect(right.last('alert')).toBeUndefined(); // l'autre joueur n'a pas activé cette alerte

    await borne.goal(matchId, 4, 'left');
    await until('fin de partie', () => borne.last('stop'));
    expect(borne.last('stop')).toMatchObject({ matchId, reason: 'finished', winner: 'left' });
    expect(await scoreOf(matchId)).toMatchObject({ status: 'FINISHED', score: { left: 3, right: 1 } });
    expect((await right.call('GET', '/me/stats')).body).toMatchObject({ played: 1, wins: 0, losses: 1 });
  });

  it("R7 : un autre joueur ne peut ni voir ni arrêter la partie, ni piloter la raquette", async () => {
    const matchId = await launch(borne, left, right);
    const stranger = await Player.create(api);
    expect((await stranger.call('GET', `/matches/${matchId}`)).status).toBe(403);
    expect((await stranger.call('POST', `/matches/${matchId}/end-request`)).status).toBe(403);
    stranger.socket.emit('pad', { dir: 1, n: 1 });
    await pause(300);
    expect(borne.last('pad')).toBeUndefined();
    stranger.close();
  });

  it('la manette fait téléphone → serveur → borne → téléphone', async () => {
    const matchId = await launch(borne, left, right);
    right.socket.emit('pad', { dir: -1, n: 7 });
    await until('commande reçue par la borne', () => borne.last('pad'));
    expect(borne.last('pad')).toMatchObject({ matchId, side: 'right', dir: -1, n: 7 });
    await borne.send({ type: 'pad_ack', matchId, n: 7 }, 0);
    await until('accusé reçu par le téléphone', () => right.last('pad:ack')?.n === 7);
  });
});

describe('Pannes', () => {
  it('borne débranchée puis revenue : la partie continue et rattrape les buts', async () => {
    const matchId = await launch(borne, left, right);
    await borne.goal(matchId, 1, 'left');
    await until('premier but', async () => (await scoreOf(matchId)).score.left === 1);

    borne.unplug();
    await until('borne vue hors ligne', () => left.last('borne:status')?.online === false);
    expect(left.last('broker:status')).toEqual({ online: true }); // c'est la borne, pas le broker

    await borne.powerOn();
    await until('borne revenue', () => left.last('borne:status')?.online === true);
    await borne.goal(matchId, 1, 'left'); // renvoyé à l'identique : déjà compté
    await borne.goal(matchId, 2, 'right'); // marqué pendant la coupure
    await until('but rattrapé', async () => (await scoreOf(matchId)).score.right === 1);
    expect(await scoreOf(matchId)).toMatchObject({ status: 'LIVE', score: { left: 1, right: 1 } });
  });

  it('borne absente trop longtemps : la partie est notée interrompue', async () => {
    const matchId = await launch(borne, left, right);
    borne.unplug();
    await until('partie interrompue', async () => (await scoreOf(matchId)).status === 'INTERRUPTED');
  });

  it('broker en panne en pleine partie : finie sur la borne, puis enregistrée au retour du broker', async () => {
    const matchId = await launch(borne, left, right);
    await borne.goal(matchId, 1, 'left');
    await until('premier but', async () => (await scoreOf(matchId)).score.left === 1);

    compose('kill', 'mqtt');
    let kept: Promise<unknown>[];
    try {
      await until('panne annoncée aux téléphones', () => left.last('broker:status')?.online === false);
      // La borne continue seule et garde ses buts en file.
      kept = [borne.goal(matchId, 2, 'right'), borne.goal(matchId, 3, 'left'), borne.goal(matchId, 4, 'left')];
      await pause(1000);
      expect(await scoreOf(matchId)).toMatchObject({ status: 'LIVE', score: { left: 1, right: 0 } });
    } finally {
      compose('up', '--detach', '--wait', 'mqtt');
    }
    await Promise.all(kept);
    await until('partie terminée', async () => (await scoreOf(matchId)).status === 'FINISHED', 15_000);
    expect((await scoreOf(matchId)).score).toEqual({ left: 3, right: 1 });
  });

  it("broker en panne : signalé à part de « borne hors ligne », départ refusé, puis reprise", async () => {
    const first = await borne.code();
    await left.join(first);
    const { body: room } = await right.join(await borne.code(first));

    compose('kill', 'mqtt');
    try {
      await until('panne annoncée aux téléphones', () => left.last('broker:status')?.online === false);
      expect((await api.call('GET', '/health')).body).toEqual({ ok: true, broker: 'down' });
      expect(left.received.some((item) => item.event === 'alert')).toBe(false); // pas d'alerte « borne hors ligne »
      const refusal = await left.call('POST', `/matches/${room.id}/start`);
      expect(refusal.status).toBe(503);
      expect(refusal.body.message).toMatch(/broker est en panne/i);
    } finally {
      compose('up', '--detach', '--wait', 'mqtt');
    }

    await until('reprise annoncée', () => left.last('broker:status')?.online === true, 15_000);
    expect((await api.call('GET', '/health')).body.broker).toBe('up');
    await until('borne de nouveau en ligne', () => left.last('borne:status')?.online === true, 15_000);
    await left.call('POST', `/matches/${room.id}/start`);
    await right.call('POST', `/matches/${room.id}/start`);
    await until('départ reçu après la panne', () => borne.last('start')?.matchId === room.id);
  });
});
