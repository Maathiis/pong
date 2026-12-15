import 'reflect-metadata';
import { plainToInstance } from 'class-transformer';
import { validateSync } from 'class-validator';
import { describe, expect, it } from 'vitest';
import { RegisterDto } from '../../src/auth/auth.dto.js';
import { corsOrigin } from '../../src/cors.js';
import { SettingsDto } from '../../src/users/settings.dto.js';

const valid = { pseudo: 'NATHAN', password: 'motdepasse', consent: true };
const errorsOf = (dto: new () => object, input: object) =>
  validateSync(plainToInstance(dto, input)).map((error) => error.property);

describe('Inscription', () => {
  it('accepte un pseudo et le met en majuscules, comme sur la matrice', () => {
    expect(errorsOf(RegisterDto, valid)).toEqual([]);
    expect(plainToInstance(RegisterDto, { ...valid, pseudo: ' nathan ' }).pseudo).toBe('NATHAN');
  });

  it.each([
    ['pseudo', { pseudo: 'A' }],
    ['pseudo', { pseudo: 'TROPLONG9' }],
    ['pseudo', { pseudo: "'; DROP" }],
    ['password', { password: 'court' }],
    ['consent', { consent: false }],
    ['consent', { consent: undefined }],
  ])('refuse un champ « %s » invalide : %j', (field, change) => {
    expect(errorsOf(RegisterDto, { ...valid, ...change })).toEqual([field]);
  });
});

describe("Seuil de l'alerte de vitesse", () => {
  it.each([1.5, 2.2, 3])('accepte x%d', (speedAlertThreshold) => {
    expect(errorsOf(SettingsDto, { speedAlertThreshold })).toEqual([]);
  });
  it.each([1.4, 3.1, 'vite'])('refuse %j', (speedAlertThreshold) => {
    expect(errorsOf(SettingsDto, { speedAlertThreshold })).toEqual(['speedAlertThreshold']);
  });
});

describe('CORS', () => {
  const allowed = (origin?: string) => {
    let answer: boolean | undefined;
    corsOrigin(origin, (_error, allow) => (answer = allow));
    return answer;
  };
  it("accepte l'appli (sans Origin) et la borne virtuelle locale", () => {
    expect(allowed(undefined)).toBe(true);
    expect(allowed('http://localhost:8000')).toBe(true);
    expect(allowed('http://127.0.0.1')).toBe(true);
  });
  it.each(['https://pirate.fr', 'http://localhost.pirate.fr', 'https://localhost:8000', 'null'])(
    'refuse %s',
    (origin) => {
      expect(allowed(origin)).toBe(false);
    },
  );
});
