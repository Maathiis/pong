import { execFileSync } from 'node:child_process';
import { join } from 'node:path';

const FILE = join(import.meta.dirname, '..', 'docker-compose.yml');

/** Pilote le banc de test Docker (base et broker jetables). */
export function compose(...args: string[]) {
  execFileSync('docker', ['compose', '-f', FILE, ...args], { stdio: 'pipe' });
}
