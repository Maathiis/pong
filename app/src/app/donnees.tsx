import { router } from 'expo-router';
import { ScrollView, View } from 'react-native';
import { useSafeAreaInsets } from 'react-native-safe-area-context';
import { Button, Header, P, T } from '@/components/ui';
import { colors } from '@/lib/theme';

/** Chaque ligne décrit ce que fait vraiment l'API (api/src/db/schema.ts, users.service.ts, deploy/sauvegarde.sh). */
const BLOCKS = [
  {
    title: 'CE QU’ON GARDE',
    color: colors.mint,
    text: 'Ton pseudo, ton mot de passe haché (illisible, même pour nous), la date de ton accord, tes réglages et tes parties.',
  },
  {
    title: 'POURQUOI',
    color: colors.apricot,
    text: 'Te connecter, jouer, et afficher ton historique et le classement. Pas de pub, pas de revente.',
  },
  {
    title: 'QUI LE VOIT',
    color: colors.sky,
    text: 'Tout le monde voit ton pseudo et ton score au classement. Le détail d’une partie est réservé à ses joueurs.',
  },
  {
    title: 'OÙ ET COMBIEN DE TEMPS',
    color: colors.lilac,
    text: 'Sur un serveur loué chez OVH, jusqu’à ce que tu supprimes ton compte. Les sauvegardes sont effacées au bout de 30 jours.',
  },
  {
    title: 'TOUT EFFACER',
    color: colors.pink,
    text: 'Réglages > Supprimer mon compte. Tes parties restent chez ton adversaire, mais sans ton pseudo.',
  },
];

/** Information sur les données personnelles (RGPD), lisible avec ou sans compte. */
export default function Donnees() {
  const insets = useSafeAreaInsets();
  return (
    <View style={{ flex: 1, backgroundColor: colors.cream }}>
      <Header title="TES DONNÉES" />
      <ScrollView contentContainerStyle={{ padding: 20, gap: 12, paddingBottom: insets.bottom + 20 }}>
        {BLOCKS.map((block) => (
          <View key={block.title} style={{ backgroundColor: colors.white, borderWidth: 3, borderColor: colors.ink }}>
            <View style={{ backgroundColor: block.color, borderBottomWidth: 3, borderColor: colors.ink, paddingVertical: 7, paddingHorizontal: 10 }}>
              <P size={9}>{block.title}</P>
            </View>
            <T size={20} style={{ paddingVertical: 8, paddingHorizontal: 10 }}>
              {block.text}
            </T>
          </View>
        ))}
        <T size={18} color={colors.inkSoft} style={{ textAlign: 'center' }}>
          Projet étudiant de Mathis et Nathan, My Digital School.
        </T>
        <Button label="RETOUR" bg={colors.white} height={50} size={11} flat onPress={() => router.back()} />
      </ScrollView>
    </View>
  );
}
