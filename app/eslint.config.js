// https://docs.expo.dev/guides/using-eslint/
const { defineConfig, globalIgnores } = require('eslint/config');
const expoConfig = require('eslint-config-expo/flat');

module.exports = defineConfig([
  globalIgnores(['android/', 'ios/', 'dist/', '.expo/', 'expo-env.d.ts']),
  expoConfig,
  {
    rules: {
      // Les apostrophes du français s'affichent très bien telles quelles.
      'react/no-unescaped-entities': 'off',
      // Conseils pour React Compiler, que l'appli n'utilise pas : signalés sans bloquer la CI.
      'react-hooks/refs': 'warn',
      'react-hooks/set-state-in-effect': 'warn',
    },
  },
]);
