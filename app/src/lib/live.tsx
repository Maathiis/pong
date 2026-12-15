import { router } from 'expo-router';
import { createContext, useCallback, useContext, useEffect, useMemo, useRef, useState, type ReactNode } from 'react';
import * as Haptics from 'expo-haptics';
import { AppState, Vibration } from 'react-native';
import { io, type Socket } from 'socket.io-client';
import { api } from './api';
import { useAuth } from './auth';
import { getServerUrl } from './config';
import { playSound } from './sounds';
import type { Alert, Match } from './types';

/**
 * Connexion temps réel avec l'API (Socket.IO) + état de la partie du joueur.
 * - `match` : la partie en cours, ou la dernière terminée tant que le joueur n'a pas fermé l'écran de fin.
 * - `broker` : faux quand l'API a perdu le broker MQTT (aucune borne joignable, même si elles sont allumées).
 * - `bornes` : statut en ligne / hors ligne de chaque borne connue.
 * - `alert` : dernière alerte reçue (seuil de vitesse, balle de match, borne hors ligne), affichée en bannière.
 * - `connected` : faux pendant une coupure réseau ; la reconnexion est automatique.
 * - `sendPad` / `padLatency` : manette du téléphone (joueur 2) et aller-retour téléphone → borne → téléphone, en ms.
 * - `manette` : vrai quand ce téléphone sert de manette (compte à rebours et partie) : écran paysage plein écran,
 *   alertes discrètes et sans vibration longue (elles se mélangeraient aux retours d'appui).
 */
interface LiveState {
  connected: boolean;
  broker: boolean;
  match: Match | null;
  bornes: Record<string, boolean>;
  alert: Alert | null;
  join: (code: string) => Promise<Match>;
  start: () => Promise<void>;
  leave: () => Promise<void>;
  playBot: () => Promise<void>;
  requestEnd: () => Promise<void>;
  sendPad: (dir: -1 | 0 | 1) => void;
  padLatency: number | null;
  manette: boolean;
  dismiss: () => void;
  dismissAlert: () => void;
  refresh: () => Promise<void>;
}

const LiveContext = createContext<LiveState | null>(null);
const ACTIVE = ['WAITING', 'READY', 'COUNTDOWN', 'LIVE'];

export const isOver = (m: Match) => m.status === 'FINISHED' || m.status === 'INTERRUPTED';

/** Ce téléphone sert-il de manette ? (joueur 2 humain, pendant le compte à rebours et la partie) */
export function isManette(m: Match | null, userId: string | undefined) {
  if (!m?.remote || !userId || (m.status !== 'COUNTDOWN' && m.status !== 'LIVE')) return false;
  return (m.remote === 'left' ? m.left?.id : m.right?.id) === userId;
}

export function LiveProvider({ children }: { children: ReactNode }) {
  const { token, user } = useAuth();
  const [connected, setConnected] = useState(false);
  const [broker, setBroker] = useState(true); // supposé en marche tant que l'API n'a rien dit
  const [match, setMatch] = useState<Match | null>(null);
  const [bornes, setBornes] = useState<Record<string, boolean>>({});
  const [alert, setAlert] = useState<Alert | null>(null);
  const [padLatency, setPadLatency] = useState<number | null>(null);
  const socketRef = useRef<Socket | null>(null);
  /** Manette : numéro de la dernière commande, heure d'envoi des commandes récentes, dernier affichage de la latence. */
  const pad = useRef({ n: 0, sentAt: new Map<number, number>(), shownAt: 0 });
  const matchRef = useRef<Match | null>(null);
  matchRef.current = match;
  const manette = isManette(match, user?.id);
  const manetteRef = useRef(false);
  manetteRef.current = manette;
  const soundsOn = useRef(false);
  soundsOn.current = !!user?.settings.retroSounds;

  const refresh = useCallback(async () => {
    const [current, list] = await Promise.all([api.currentMatch(), api.bornes()]);
    setBornes(Object.fromEntries(list.map((b) => [b.id, b.online])));
    // On garde l'écran de fin affiché si la dernière partie vient de se terminer.
    setMatch((prev) => current ?? (prev && isOver(prev) ? prev : null));
  }, []);

  /** Bruitages et retours haptiques quand la partie change. */
  const react = useCallback(
    (prev: Match | null, next: Match) => {
      if (!soundsOn.current || prev?.id !== next.id) return;
      const myScore = (m: Match) => m.score.left + m.score.right;
      if (prev.status !== 'COUNTDOWN' && next.status === 'COUNTDOWN') playSound('depart');
      else if (isOver(next) && !isOver(prev)) {
        const mySide = next.left?.id === user?.id ? 'left' : 'right';
        playSound(next.winner === mySide ? 'victoire' : 'defaite');
      } else if (myScore(next) > myScore(prev)) playSound('point');
    },
    [user?.id],
  );

  useEffect(() => {
    if (!token) return;
    const socket = io(getServerUrl(), { auth: { token }, transports: ['websocket'], reconnectionDelay: 1000 });
    socketRef.current = socket;
    socket.on('connect', () => {
      setConnected(true);
      refresh().catch(() => undefined); // on rattrape ce qui a pu se passer pendant la coupure
    });
    socket.on('disconnect', () => setConnected(false));
    socket.on('connect_error', () => setConnected(false));
    socket.on('match:update', (m: Match) => {
      const prev = matchRef.current;
      if (m.status === 'CANCELLED') {
        if (prev?.id === m.id) setMatch(null);
        return;
      }
      react(prev, m);
      // manette : un petit choc à chaque point, plus marqué quand c'est moi qui marque
      if (manetteRef.current && prev?.id === m.id) {
        const side = m.remote ?? 'right';
        const other = side === 'left' ? 'right' : 'left';
        if (m.score[side] > prev.score[side])
          Haptics.notificationAsync(Haptics.NotificationFeedbackType.Success).catch(() => undefined);
        else if (m.score[other] > prev.score[other])
          Haptics.notificationAsync(Haptics.NotificationFeedbackType.Warning).catch(() => undefined);
      }
      // Je viens d'être ajouté à une partie : on affiche l'onglet MATCH.
      if (!prev && ACTIVE.includes(m.status)) router.navigate('/match');
      setMatch(m);
    });
    socket.on('match:left', ({ id }: { id: string }) => setMatch((prev) => (prev?.id === id ? null : prev)));
    socket.on('broker:status', ({ online }: { online: boolean }) => setBroker(online));
    socket.on('borne:status', (b: { id: string; online: boolean }) =>
      setBornes((prev) => ({ ...prev, [b.id]: b.online })),
    );
    socket.on('pad:ack', ({ n }: { n: number }) => {
      const p = pad.current;
      const sent = p.sentAt.get(n);
      if (sent === undefined) return;
      p.sentAt.delete(n);
      const now = Date.now();
      // au plus 2 rafraîchissements par seconde : pas besoin de redessiner l'écran à chaque commande
      if (now - p.shownAt > 500) {
        p.shownAt = now;
        setPadLatency(now - sent);
      }
    });
    socket.on('alert', (a: Alert) => {
      setAlert(a);
      if (!manetteRef.current) Vibration.vibrate(a.kind === 'borne_offline' ? [0, 120, 80, 120] : 200);
      if (soundsOn.current) playSound('alerte');
    });
    return () => {
      socket.removeAllListeners();
      socket.disconnect();
      socketRef.current = null;
      setConnected(false);
    };
  }, [token, refresh, react]);

  // Retour au premier plan : le système a pu couper la connexion pendant que l'appli dormait.
  useEffect(() => {
    const sub = AppState.addEventListener('change', (state) => {
      if (state !== 'active') return;
      const socket = socketRef.current;
      if (socket && !socket.connected) socket.connect();
      refresh().catch(() => undefined);
    });
    return () => sub.remove();
  }, [refresh]);

  // La partie démarre et ce téléphone devient la manette : on l'affiche, où que soit le joueur
  // (Réglages, détail d'une partie ouvert…), sinon il resterait sans onglets ni boutons.
  // Nouvelle partie : la latence de la précédente ne veut plus rien dire (la borne n'envoie peut-être pas pad_ack).
  useEffect(() => {
    if (!manette) return;
    pad.current.sentAt.clear();
    setPadLatency(null);
    if (router.canDismiss()) router.dismissAll();
    router.navigate('/match');
  }, [manette, match?.id]);

  // L'alerte s'efface toute seule au bout de 5 s.
  useEffect(() => {
    if (!alert) return;
    const t = setTimeout(() => setAlert(null), 5000);
    return () => clearTimeout(t);
  }, [alert]);

  useEffect(() => {
    if (!user) setMatch(null);
  }, [user]);

  /** Commande de manette : envoyée en « volatile » (perdue plutôt que rejouée en retard après une coupure). */
  const sendPad = useCallback((dir: -1 | 0 | 1) => {
    const p = pad.current;
    p.n += 1;
    p.sentAt.set(p.n, Date.now());
    if (p.sentAt.size > 50) p.sentAt.delete(p.sentAt.keys().next().value!); // la borne n'accuse pas toujours réception
    socketRef.current?.volatile.emit('pad', { dir, n: p.n });
  }, []);

  const value = useMemo<LiveState>(
    () => ({
      connected,
      broker,
      match,
      bornes,
      alert,
      join: async (code) => {
        const m = await api.join(code);
        setMatch(m);
        return m;
      },
      start: async () => {
        if (match) setMatch(await api.start(match.id));
      },
      playBot: async () => {
        if (match) setMatch(await api.playBot(match.id));
      },
      leave: async () => {
        if (!match) return;
        await api.leave(match.id);
        setMatch(null);
      },
      requestEnd: async () => {
        if (match) setMatch(await api.requestEnd(match.id));
      },
      sendPad,
      padLatency,
      manette,
      dismiss: () => setMatch(null),
      dismissAlert: () => setAlert(null),
      refresh,
    }),
    [connected, broker, match, bornes, alert, refresh, sendPad, padLatency, manette],
  );

  return <LiveContext.Provider value={value}>{children}</LiveContext.Provider>;
}

export function useLive() {
  const ctx = useContext(LiveContext);
  if (!ctx) throw new Error('useLive doit être utilisé dans <LiveProvider>');
  return ctx;
}
