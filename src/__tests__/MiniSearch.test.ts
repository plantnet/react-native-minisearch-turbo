import MiniSearch from '../index';
import NativeMinisearchTurbo from '../NativeMinisearchTurbo';

jest.mock('../NativeMinisearchTurbo', () => ({
  __esModule: true,
  default: {
    createIndex: jest.fn(() => 7),
    releaseIndex: jest.fn(),
    addAll: jest.fn(),
    addAllAsync: jest.fn(() => Promise.resolve()),
    addAllFromFile: jest.fn(() => Promise.resolve(3)),
    discard: jest.fn(),
    removeAll: jest.fn(),
    vacuum: jest.fn(() => Promise.resolve()),
    has: jest.fn(() => true),
    getStoredFields: jest.fn(() => '{"title":"a"}'),
    getCounts: jest.fn(() => ({
      documentCount: 2,
      termCount: 5,
      dirtCount: 0,
    })),
    search: jest.fn(() => ({ results: [], total: 0 })),
    searchAsync: jest.fn(() => Promise.resolve({ results: [], total: 0 })),
    toJSON: jest.fn(() => '{"documentCount":0}'),
    loadJSON: jest.fn(),
    loadJSONAsync: jest.fn(() => Promise.resolve()),
    loadJSONFile: jest.fn(() => Promise.resolve()),
    saveSnapshot: jest.fn(() => Promise.resolve()),
    loadSnapshot: jest.fn(() => Promise.resolve()),
  },
}));

const native = jest.mocked(NativeMinisearchTurbo);

const result = (
  id: string,
  score: number,
  terms: string[],
  extra: object = {}
) => ({
  id,
  score,
  terms,
  queryTerms: terms,
  match: {},
  ...extra,
});

describe('MiniSearch (JavaScript side)', () => {
  beforeEach(() => jest.clearAllMocks());

  test('sends the options without the JavaScript-only ones', () => {
    // eslint-disable-next-line no-new
    new MiniSearch({
      fields: ['title'],
      processTerm: 'foldDiacritics',
      searchOptions: { prefix: true, where: { field: 'kind', in: ['a'] } },
      autoSuggestOptions: { fuzzy: 0.2 },
    });
    expect(JSON.parse(native.createIndex.mock.calls[0]![0])).toEqual({
      fields: ['title'],
      processTerm: 'foldDiacritics',
      searchOptions: { prefix: true, filter: { field: 'kind', in: ['a'] } },
    });
  });

  test('refuses JavaScript callbacks the native engine cannot run', () => {
    expect(
      () => new MiniSearch({ fields: ['a'], tokenize: () => [] } as never)
    ).toThrow(/tokenize/);
    expect(
      () => new MiniSearch({ fields: ['a'], processTerm: (() => 'x') as never })
    ).toThrow(/processTerm/);
    const index = new MiniSearch({ fields: ['a'] });
    expect(() => index.search('x', { prefix: (() => true) as never })).toThrow(
      /prefix/
    );
    expect(() => new MiniSearch({} as never)).toThrow(/fields/);
  });

  test('serializes queries, the wildcard and native filters', () => {
    const index = new MiniSearch({ fields: ['a'] });
    index.search(
      {
        combineWith: 'AND_NOT',
        queries: [MiniSearch.wildcard, { queries: ['x'], prefix: true }],
      },
      { where: [{ field: 'kind', in: ['species'] }], limit: 3 }
    );
    const [, queryJson, optionsJson] = native.search.mock.calls[0]!;
    expect(JSON.parse(queryJson)).toEqual({
      combineWith: 'AND_NOT',
      queries: [{ $wildcard: true }, { prefix: true, queries: ['x'] }],
    });
    expect(JSON.parse(optionsJson)).toEqual({
      filter: [{ field: 'kind', in: ['species'] }],
      limit: 3,
    });
  });

  test('a JavaScript filter runs on every native result, then the limit applies', () => {
    native.search.mockReturnValueOnce({
      results: [
        result('a', 3, ['x'], { keep: true }),
        result('b', 2, ['x']),
        result('c', 1, ['x'], { keep: true }),
      ],
      total: 3,
    });
    const index = new MiniSearch({ fields: ['a'] });
    const results = index.search('x', {
      filter: (r) => r.keep === true,
      limit: 1,
    });
    expect(JSON.parse(native.search.mock.calls[0]![2])).toEqual({ limit: 0 });
    expect(results.map((r) => r.id)).toEqual(['a']);
  });

  test('autoSuggest groups the results by matched terms, AND + prefix on the last term', () => {
    native.search.mockReturnValueOnce({
      results: [
        result('a', 4, ['zen', 'art']),
        result('b', 2, ['zen', 'art']),
        result('c', 5, ['zen']),
      ],
      total: 3,
    });
    const index = new MiniSearch({ fields: ['a'] });
    expect(index.autoSuggest('zen ar')).toEqual([
      { suggestion: 'zen', terms: ['zen'], score: 5 },
      { suggestion: 'zen art', terms: ['zen', 'art'], score: 3 },
    ]);
    expect(JSON.parse(native.search.mock.calls[0]![2])).toEqual({
      combineWith: 'AND',
      prefix: 'last',
    });
  });

  test('ids cross as JSON, so 1 and "1" stay distinct', () => {
    const index = new MiniSearch({ fields: ['a'] });
    index.has(1);
    index.has('1');
    index.discard('x');
    expect(native.has.mock.calls.map((call) => call[1])).toEqual(['1', '"1"']);
    expect(native.discard).toHaveBeenCalledWith(7, '"x"');
    expect(index.getStoredFields(1)).toEqual({ title: 'a' });
    expect(() => index.has(undefined)).toThrow(/invalid document id/);
  });

  test('a released index refuses every call, and a failed load releases its index', async () => {
    const index = new MiniSearch({ fields: ['a'] });
    index.release();
    index.release();
    expect(native.releaseIndex).toHaveBeenCalledTimes(1);
    expect(index.isReleased).toBe(true);
    expect(() => index.search('x')).toThrow(/released/);

    native.loadSnapshot.mockRejectedValueOnce(
      new Error('MiniSearch snapshot: not a snapshot file')
    );
    await expect(
      MiniSearch.loadSnapshot('/x', { fields: ['a'] })
    ).rejects.toThrow(/not a snapshot/);
    expect(native.releaseIndex).toHaveBeenCalledTimes(2);
  });

  test('files and snapshots go to the native side as paths', async () => {
    const index = new MiniSearch({ fields: ['a'] });
    await expect(
      index.addAllFromFile('/data.json', {
        layout: 'keyed',
        extraFields: { kind: 's' },
      })
    ).resolves.toBe(3);
    expect(native.addAllFromFile).toHaveBeenCalledWith(
      7,
      '/data.json',
      'keyed',
      '{"kind":"s"}'
    );
    await index.saveSnapshot('/index.bin');
    expect(native.saveSnapshot).toHaveBeenCalledWith(7, '/index.bin');
    expect(index.documentCount).toBe(2);
    expect(index.toJSON()).toEqual({ documentCount: 0 });
  });
});
