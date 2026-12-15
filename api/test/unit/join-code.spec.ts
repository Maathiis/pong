import { describe, expect, it } from 'vitest';
import { newJoinCode, normalizeJoinCode } from '../../src/matches/matches.service.js';

describe('QR code de la borne', () => {
  it('fait 13 caractères sans 0, O, 1 ni I (il doit tenir dans la matrice 24 × 24)', () => {
    for (let round = 0; round < 500; round++)
      expect(newJoinCode()).toMatch(/^PONG:[2-9A-HJ-NP-Z]{8}$/);
  });

  it('ne se répète pas', () => {
    const codes = new Set(Array.from({ length: 1000 }, newJoinCode));
    expect(codes.size).toBe(1000);
  });

  it('accepte un code recopié en minuscules avec des espaces', () => {
    expect(normalizeJoinCode(' pong:7k3qx9mz ')).toBe('PONG:7K3QX9MZ');
  });

  it.each(['https://exemple.fr', 'PONG:7K3QX9M', 'PONG:7K3QX9M0', '', null, 42, { code: 'PONG:7K3QX9MZ' }])(
    'refuse %j',
    (raw) => {
      expect(normalizeJoinCode(raw)).toBeNull();
    },
  );
});
