import { defineConfig } from 'vitest/config';

export default defineConfig({
  test: {
    projects: [
      {
        test: { name: 'unit', include: ['test/unit/**/*.spec.ts'] },
      },
      {
        test: {
          name: 'e2e',
          include: ['test/e2e/**/*.spec.ts'],
          globalSetup: 'test/e2e/global-setup.ts',
          fileParallelism: false, // une seule base et un seul broker pour tous les fichiers
          testTimeout: 30_000,
          hookTimeout: 60_000,
          env: {
            DATABASE_URL: 'postgres://pong:pong@127.0.0.1:55432/pong',
            MQTT_URL: 'mqtt://127.0.0.1:11883',
            MQTT_USERNAME: 'pong-api',
            MQTT_PASSWORD: 'test-api',
            JWT_SECRET: 'secret-du-banc-de-test',
            TARGET_SCORE: '3',
            OFFLINE_GRACE_S: '3',
          },
        },
      },
    ],
  },
});
