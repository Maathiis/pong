import { compose } from './compose.js';

export function setup() {
  compose('down', '--volumes');
  compose('up', '--detach', '--wait');
}

export function teardown() {
  compose('down', '--volumes');
}
