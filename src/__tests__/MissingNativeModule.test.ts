import MiniSearch from '../index';

// What TurboModuleRegistry.get answers in Jest, on web, or in an app not rebuilt with the package
jest.mock('../NativeMinisearchTurbo', () => ({
  __esModule: true,
  default: null,
}));

test('importing works without the native module, creating an index explains what is missing', () => {
  expect(() => new MiniSearch({ fields: ['a'] })).toThrow(/New Architecture/);
});
