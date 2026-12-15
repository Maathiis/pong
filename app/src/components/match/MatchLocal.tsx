import { View } from 'react-native';
import { Card, P, StatusDot, T } from '@/components/ui';
import { colors } from '@/lib/theme';
import { useNow } from '@/lib/useNow';
import { MatchScreen, PlayersCard } from './shared';

const STEPS = [
  'Attends le point rouge en haut à droite.',
  'Appuie sur un bouton de la borne.',
  'Joue à gauche avec les 2 boutons.',
];

/**
 * Broker en panne : scanner ne sert à rien, mais la borne sait jouer seule contre le bot
 * (firmware/borne/borne.ino, étape REPOS : hors ligne, un appui sur un bouton lance une partie locale).
 * L'écran de scan revient tout seul quand le broker répond de nouveau.
 */
export function MatchLocal() {
  return (
    <MatchScreen>
      <PlayersCard left="TOI" right="BOT" />
      <OfflineMatrix />
      <View style={{ alignItems: 'center', gap: 10 }}>
        <P size={13} style={{ textAlign: 'center' }}>
          JOUE SANS RÉSEAU
        </P>
        <T size={22} style={{ textAlign: 'center' }}>
          Le broker est en panne, mais la borne sait jouer seule : toi contre le bot.
        </T>
      </View>
      <Card style={{ alignSelf: 'stretch', gap: 12 }}>
        {STEPS.map((step, index) => (
          <View key={step} style={{ flexDirection: 'row', alignItems: 'center', gap: 12 }}>
            <View
              style={{ backgroundColor: colors.apricot, borderWidth: 3, borderColor: colors.ink, paddingVertical: 5, paddingHorizontal: 8 }}
            >
              <P size={11}>{index + 1}</P>
            </View>
            <T size={21} style={{ flex: 1 }}>
              {step}
            </T>
          </View>
        ))}
      </Card>
      <View style={{ alignSelf: 'stretch', marginTop: 'auto', gap: 12 }}>
        <T size={20} color={colors.inkSoft} style={{ textAlign: 'center' }}>
          Partie en 7 points, hors historique.
        </T>
        <StatusDot boxed ok={false}>
          Broker en panne · reconnexion…
        </StatusDot>
      </View>
    </MatchScreen>
  );
}

/** La matrice telle qu'on la voit hors ligne : « PONG » et le point rouge qui clignote en haut à droite. */
function OfflineMatrix() {
  const blink = Math.floor(useNow(true, 500) / 500) % 2 === 0;
  return (
    <View
      accessible
      accessibilityLabel="Matrice de la borne, point rouge clignotant en haut à droite"
      style={{
        width: 120,
        height: 120,
        backgroundColor: colors.ink,
        borderWidth: 6,
        borderColor: colors.orange,
        alignItems: 'center',
        justifyContent: 'center',
      }}
    >
      <P size={16} color={colors.sky}>
        PONG
      </P>
      <View
        style={{ position: 'absolute', top: 6, right: 6, width: 14, height: 14, backgroundColor: colors.offline, opacity: blink ? 1 : 0.15 }}
      />
    </View>
  );
}
