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

// The mock above always provides the module
const native = jest.mocked(NativeMinisearchTurbo!);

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
      limit: 0,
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
    // As in MiniSearch: no id is not an error for a lookup
    expect(index.has(undefined)).toBe(false);
    expect(index.getStoredFields(undefined)).toBeUndefined();
    expect(() => index.discard(undefined)).toThrow(/invalid document id/);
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

  test('removeAll removes the given documents only, and refuses an undefined list', () => {
    const index = new MiniSearch<{ id: string; title: string }>({
      fields: ['title'],
    });
    index.removeAll([
      { id: 'a', title: 'x' },
      { id: 'b', title: 'y' },
    ]);
    expect(native.discard.mock.calls.map((call) => call[1])).toEqual([
      '"a"',
      '"b"',
    ]);
    expect(native.removeAll).not.toHaveBeenCalled();
    expect(() => index.removeAll(undefined)).toThrow(
      /Expected documents to be present/
    );
    expect(native.removeAll).not.toHaveBeenCalled();
    index.removeAll();
    expect(native.removeAll).toHaveBeenCalledTimes(1);
  });

  test('remove and replace find the document by its id field', () => {
    const index = new MiniSearch<{ name: string }>({
      fields: ['name'],
      idField: 'name',
    });
    index.remove({ name: 'Quercus' });
    expect(native.discard).toHaveBeenLastCalledWith(7, '"Quercus"');
    index.replace({ name: 'Fagus' });
    expect(native.discard).toHaveBeenLastCalledWith(7, '"Fagus"');
    expect(JSON.parse(native.addAll.mock.calls[0]![1])).toEqual([
      { name: 'Fagus' },
    ]);
    expect(() => index.remove({} as never)).toThrow(/ID field "name"/);
  });

  test('dirtFactor and isVacuuming follow MiniSearch', () => {
    native.getCounts.mockReturnValueOnce({ documentCount: 6, dirtCount: 3 });
    const index = new MiniSearch({ fields: ['a'] });
    expect(index.dirtFactor).toBe(0.3);
    expect(index.isVacuuming).toBe(false);
  });

  test('isVacuuming is true while a vacuum runs', async () => {
    let finish = () => {};
    native.vacuum.mockReturnValueOnce(
      new Promise<void>((resolve) => {
        finish = resolve;
      })
    );
    const index = new MiniSearch({ fields: ['a'] });
    const vacuum = index.vacuum();
    expect(index.isVacuuming).toBe(true);
    finish();
    await vacuum;
    expect(index.isVacuuming).toBe(false);
  });

  test('ids are looked up with the text the document was indexed with', () => {
    const index = new MiniSearch({ fields: ['a'] });
    const date = new Date(Date.UTC(2024, 0, 1));
    index.add({ id: date, a: 'x' });
    index.has(date);
    index.has(BigInt(12));
    expect(JSON.parse(native.addAll.mock.calls[0]![1])[0].id).toBe(
      date.toString()
    );
    expect(native.has.mock.calls.map((call) => call[1])).toEqual([
      JSON.stringify(date.toString()),
      '"12"',
    ]);
  });

  test('documents cross as JSON with the text MiniSearch would index for other values', () => {
    const index = new MiniSearch({ fields: ['a', 'b', 'c', 'd'] });
    const date = new Date(Date.UTC(2024, 0, 1));
    index.addAll([{ id: 1, a: date, b: NaN, c: Infinity, d: BigInt(12) }]);
    expect(JSON.parse(native.addAll.mock.calls[0]![1])).toEqual([
      { id: 1, a: date.toString(), b: 'NaN', c: 'Infinity', d: '12' },
    ]);
  });

  test('an explicit undefined option restores the default, Infinity stays a number', () => {
    const index = new MiniSearch({
      fields: ['a'],
      searchOptions: { fuzzy: 0.2, filter: () => false },
    });
    native.search.mockReturnValueOnce({
      results: [result('a', 1, ['x'])],
      total: 1,
    });
    const results = index.search('x', {
      fuzzy: undefined,
      filter: undefined,
      maxFuzzy: Infinity,
    });
    expect(JSON.parse(native.search.mock.calls[0]![2])).toEqual({
      fuzzy: null,
      maxFuzzy: Number.MAX_VALUE,
    });
    // The global JavaScript filter is overridden by the explicit undefined
    expect(results.map((r) => r.id)).toEqual(['a']);
  });

  test('where and limit are refused inside a query object', () => {
    const index = new MiniSearch({ fields: ['a'] });
    expect(() =>
      index.search({
        queries: ['x'],
        where: { field: 'k', in: ['a'] },
      } as never)
    ).toThrow(/whole search/);
    expect(() => index.search({ queries: ['x'], limit: 3 } as never)).toThrow(
      /whole search/
    );
  });

  test('autoSuggest considers every match, its own limit keeps suggestions', () => {
    const index = new MiniSearch({
      fields: ['a'],
      searchOptions: { limit: 1 },
    });
    native.search.mockReturnValueOnce({
      results: [
        result('a', 4, ['oak']),
        result('b', 2, ['oakland']),
        result('c', 1, ['oaks']),
      ],
      total: 3,
    });
    expect(
      index.autoSuggest('oak', { limit: 2 }).map((s) => s.suggestion)
    ).toEqual(['oak', 'oakland']);
    expect(JSON.parse(native.search.mock.calls[0]![2])).toMatchObject({
      limit: 0,
    });
  });
});
