import { Logger } from '@nestjs/common';
import { createApp } from './setup.js';

async function bootstrap() {
  const app = await createApp();
  app.enableShutdownHooks();
  const port = Number(process.env.PORT ?? 3000);
  await app.listen(port, '0.0.0.0');
  new Logger('Api').log(`API prête sur http://localhost:${port}/api`);
}
await bootstrap();
