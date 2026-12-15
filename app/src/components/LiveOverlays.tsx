import { usePathname } from 'expo-router';
import { Pressable, View } from 'react-native';
import { useSafeAreaInsets } from 'react-native-safe-area-context';
import { P, T } from '@/components/ui';
import { useLive } from '@/lib/live';
import { block, colors } from '@/lib/theme';

const ALERT_BG = { speed: colors.orange, match_point: colors.apricot, borne_offline: colors.pink } as const;

/**
 * Au-dessus de tous les onglets :
 *  - bandeau « hors ligne » pendant une coupure réseau (la reconnexion est automatique) ;
 *  - bandeau « broker en panne » : le serveur répond, mais il ne peut plus joindre aucune borne ;
 *  - bannière d'alerte (seuil de vitesse, balle de match, borne hors ligne), touchée pour fermer.
 */
export function LiveOverlays() {
  const insets = useSafeAreaInsets();
  const { connected, broker, match, alert, dismissAlert, manette } = useLive();
  // L'écran « joue sans réseau » annonce déjà la panne : pas de bandeau par-dessus son titre.
  const onLocalScreen = usePathname() === '/match' && !match;
  // Deux pannes différentes : le téléphone a perdu le serveur, ou le serveur a perdu le broker MQTT.
  const outage = !connected
    ? { bg: colors.pink, dot: colors.offline, text: 'HORS LIGNE · RECONNEXION…' }
    : !broker && !onLocalScreen
      ? {
          bg: colors.apricot,
          dot: colors.orange,
          // Hors d'une partie, la borne peut encore jouer seule contre le bot (voir MatchLocal). Une partie lancée
          // continue sur la borne, sauf pour la manette : ses commandes n'arrivent plus.
          text: !match
            ? 'BROKER EN PANNE · BOT TOUJOURS JOUABLE'
            : match.status === 'LIVE' && !manette
              ? 'BROKER EN PANNE · LA PARTIE CONTINUE'
              : 'BROKER EN PANNE · BORNE INJOIGNABLE',
        }
      : null;
  if (manette) {
    // Manette : bandeau fin en haut, transparent au toucher, pour ne jamais voler un appui sur HAUT / BAS.
    const band = outage ?? (alert ? { bg: ALERT_BG[alert.kind], text: `${alert.title} ${alert.body}` } : null);
    if (!band) return null;
    return (
      <View
        pointerEvents="none"
        accessibilityRole="alert"
        accessibilityLabel={band.text}
        style={{
          position: 'absolute',
          top: insets.top + 6,
          alignSelf: 'center',
          maxWidth: '60%',
          backgroundColor: band.bg,
          borderWidth: 3,
          borderColor: colors.ink,
          paddingVertical: 4,
          paddingHorizontal: 10,
        }}
      >
        <T size={18} numberOfLines={1}>
          {band.text}
        </T>
      </View>
    );
  }
  return (
    <>
      <View pointerEvents="box-none" style={{ position: 'absolute', top: insets.top + 6, left: 12, right: 12 }}>
        {outage && (
          <View
            accessibilityRole="alert"
            style={[
              block(3),
              {
                backgroundColor: outage.bg,
                paddingVertical: 6,
                paddingHorizontal: 10,
                flexDirection: 'row',
                gap: 10,
                alignItems: 'center',
              },
            ]}
          >
            <View style={{ width: 10, height: 10, backgroundColor: outage.dot }} />
            <P size={8} style={{ flex: 1 }}>
              {outage.text}
            </P>
          </View>
        )}
      </View>
      {/* L'alerte s'affiche en bas, au-dessus des onglets, pour ne pas cacher le score. */}
      <View
        pointerEvents="box-none"
        style={{ position: 'absolute', bottom: 84 + insets.bottom + 10, left: 12, right: 12 }}
      >
        {alert && (
          <Pressable
            accessibilityRole="alert"
            accessibilityLabel={`${alert.title}. ${alert.body}`}
            onPress={dismissAlert}
            style={[block(4), { backgroundColor: ALERT_BG[alert.kind], padding: 12, gap: 4 }]}
          >
            <P size={11}>{alert.title}</P>
            <T size={21}>{alert.body}</T>
          </Pressable>
        )}
      </View>
    </>
  );
}
