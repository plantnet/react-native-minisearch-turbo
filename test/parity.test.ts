/**
 * Differential tests: the C++ engine against MiniSearch itself, on the same documents and queries.
 */
import { writeFileSync } from 'node:fs';
import { join } from 'node:path';

import MiniSearchJs from 'minisearch';

import { buildCli, runNative, tempDir } from './native/harness';
import {
  foldDiacritics,
  PLANTS,
  syntheticDocuments,
  TRICKY_DOCUMENTS,
} from './corpus';

type JsResult = {
  id: unknown;
  score: number;
  queryTerms: string[];
  match: Record<string, string[]>;
} & Record<string, unknown>;
type NativeResult = {
  id: unknown;
  score: number;
  terms: string[];
  queryTerms: string[];
  match: Record<string, string[]>;
  stored: Record<string, unknown> | null;
};

const OPTIONS = {
  fields: ['title', 'text', 'tags'],
  storeFields: ['title', 'year', 'category'],
};
const DOCUMENTS = syntheticDocuments(400);

// At load, not in beforeAll: the describe blocks below run the engine while Jest collects the tests
buildCli();

const sortKey = (result: { id: unknown; score: number }) =>
  `${(1e6 - result.score).toPrecision(12)} ${JSON.stringify(result.id)}`;

const canonicalMatch = (match: Record<string, string[]>) =>
  Object.keys(match)
    .sort()
    .map((term) => `${term}:${match[term]!.join(',')}`);

/** Same documents, scores (to 1e-9), query terms and matches; ties may come in another order */
const expectSameResults = (
  native: NativeResult[],
  js: JsResult[],
  storeFields: string[] = []
) => {
  expect(native.map((r) => r.id).sort()).toEqual(js.map((r) => r.id).sort());
  const sortedNative = [...native].sort((a, b) =>
    sortKey(a).localeCompare(sortKey(b))
  );
  const sortedJs = [...js].sort((a, b) => sortKey(a).localeCompare(sortKey(b)));
  sortedJs.forEach((expected, index) => {
    const actual = sortedNative[index]!;
    expect(actual.id).toEqual(expected.id);
    expect(actual.score).toBeCloseTo(expected.score, 9);
    expect([...actual.queryTerms].sort()).toEqual(
      [...expected.queryTerms].sort()
    );
    expect(canonicalMatch(actual.match)).toEqual(
      canonicalMatch(expected.match)
    );
    for (const field of storeFields) {
      expect(actual.stored?.[field]).toEqual(expected[field]);
    }
  });
  // Ranked the same: scores never increase
  for (let i = 1; i < native.length; i++) {
    expect(native[i]!.score).toBeLessThanOrEqual(native[i - 1]!.score + 1e-12);
  }
};

const QUERIES: {
  query: unknown;
  options?: Record<string, unknown>;
  jsOptions?: Record<string, unknown>;
}[] = [
  { query: 'ba' },
  { query: 'bace' },
  { query: 'ba ce di' },
  { query: 'Ba-ce, di!' },
  { query: 'ba', options: { prefix: true } },
  { query: 'qua', options: { prefix: true } },
  { query: 'bacedi', options: { fuzzy: 0.2 } },
  { query: 'bacedi', options: { fuzzy: 0.4, maxFuzzy: 2 } },
  { query: 'bacedi', options: { fuzzy: 2 } },
  { query: 'bace', options: { fuzzy: 1, prefix: true } },
  { query: 'ba ce', options: { combineWith: 'AND' } },
  { query: 'ba ce', options: { combineWith: 'AND', prefix: true } },
  { query: 'ba ce', options: { combineWith: 'AND_NOT' } },
  { query: 'ba ste', options: { boost: { title: 3, tags: 0.5 } } },
  { query: 'ba ste', options: { fields: ['title'] } },
  {
    query: 'ba',
    options: { prefix: true, fuzzy: 0.3, weights: { fuzzy: 0.1, prefix: 0.9 } },
  },
  { query: 'ba ce', options: { bm25: { k: 1.6, b: 0.5, d: 0.9 } } },
  { query: '42' },
  { query: 'ü é', options: { prefix: true } },
  {
    query: 'ba ce di',
    options: { prefix: 'last', combineWith: 'AND' },
    jsOptions: {
      prefix: (_t: string, i: number, terms: string[]) =>
        i === terms.length - 1,
      combineWith: 'AND',
    },
  },
  {
    query: {
      combineWith: 'AND',
      queries: [
        'ba',
        { combineWith: 'OR', prefix: true, queries: ['ce', 'qua'] },
      ],
    },
  },
  {
    query: { combineWith: 'AND_NOT', queries: [{ $wildcard: true }, 'ba'] },
    jsOptions: { __wildcardTree: true },
  },
  { query: { $wildcard: true }, jsOptions: { __wildcard: true } },
];

const toJsQuery = (
  query: unknown,
  jsOptions?: Record<string, unknown>
): any => {
  if (jsOptions?.__wildcard) return MiniSearchJs.wildcard;
  if (jsOptions?.__wildcardTree) {
    const tree = query as { combineWith: string; queries: unknown[] };
    return {
      ...tree,
      queries: [MiniSearchJs.wildcard, ...tree.queries.slice(1)],
    };
  }
  return query;
};
const jsSearchOptions = (
  jsOptions?: Record<string, unknown>,
  options?: Record<string, unknown>
) => {
  if (!jsOptions || jsOptions.__wildcard || jsOptions.__wildcardTree)
    return options ?? {};
  return jsOptions;
};

describe('search parity with MiniSearch', () => {
  const js = new MiniSearchJs(OPTIONS);
  js.addAll(DOCUMENTS);
  const outputs = runNative(OPTIONS, [
    { op: 'addAll', documents: DOCUMENTS },
    { op: 'counts' },
    ...QUERIES.map(({ query, options }) => ({ op: 'search', query, options })),
  ]);

  test('indexes the same documents and terms', () => {
    expect(outputs[0]!.ok).toBe(true);
    expect(outputs[1]!.value).toEqual({
      documentCount: js.documentCount,
      termCount: js.termCount,
      dirtCount: 0,
    });
  });

  QUERIES.forEach(({ query, options, jsOptions }, index) => {
    test(`query ${JSON.stringify(query)} ${JSON.stringify(options ?? {})}`, () => {
      const output = outputs[index + 2]!;
      expect(output.error).toBeUndefined();
      const expected = js.search(
        toJsQuery(query, jsOptions),
        jsSearchOptions(jsOptions, options)
      ) as JsResult[];
      expectSameResults(
        output.value as NativeResult[],
        expected,
        OPTIONS.storeFields
      );
    });
  });
});

describe('typos over a dense vocabulary', () => {
  // Branches of every size share prefixes, and the last terms close a branch: the skips of the
  // edit-distance search land on all the edges of the term list
  const syllables = [
    'ba',
    'be',
    'bi',
    'ca',
    'ce',
    'ra',
    're',
    'ri',
    'za',
    'zy',
  ];
  const words: string[] = [];
  for (const first of syllables) {
    for (const second of syllables) {
      words.push(first + second);
      for (const third of syllables.slice(
        0,
        (first.charCodeAt(1) + second.length) % 7
      )) {
        words.push(first + second + third);
      }
    }
  }
  const documents = words.map((word, id) => ({
    id,
    text: `${word} ${words[(id * 7) % words.length]}`,
  }));
  const options = { fields: ['text'] };
  const queries = [
    'baba',
    'bacera',
    'zyzy',
    'zyzyzy',
    'rire',
    'cecece',
    'bebi',
    'riza',
    'abab',
    'zzzz',
  ];
  const searches = queries.flatMap((query) =>
    [1, 2, 3].map((fuzzy) => ({ query, options: { fuzzy } }))
  );
  const js = new MiniSearchJs(options);
  js.addAll(documents);
  const outputs = runNative(options, [
    { op: 'addAll', documents },
    ...searches.map(({ query, options: searchOptions }) => ({
      op: 'search',
      query,
      options: searchOptions,
    })),
  ]);

  searches.forEach(({ query, options: searchOptions }, index) => {
    test(`${query} ${JSON.stringify(searchOptions)}`, () => {
      const output = outputs[index + 1]!;
      expect(output.error).toBeUndefined();
      expectSameResults(
        output.value as NativeResult[],
        js.search(query, searchOptions) as JsResult[]
      );
    });
  });
});

describe('native filters and limit', () => {
  const js = new MiniSearchJs(OPTIONS);
  js.addAll(DOCUMENTS);
  const outputs = runNative(OPTIONS, [
    { op: 'addAll', documents: DOCUMENTS },
    {
      op: 'search',
      query: 'ba',
      options: { prefix: true, filter: { field: 'category', in: ['a', 'c'] } },
    },
    {
      op: 'search',
      query: 'ba',
      options: {
        prefix: true,
        filter: [
          { field: 'category', in: ['a'] },
          { field: 'year', prefix: ['199'] },
        ],
      },
    },
    { op: 'search', query: 'ba', options: { prefix: true, limit: 5 } },
    {
      op: 'search',
      query: 'ba',
      options: { prefix: true, filter: { field: 'id', prefix: ['doc-'] } },
    },
  ]);

  test('a filter clause keeps the documents with one of the values', () => {
    const expected = js.search('ba', {
      prefix: true,
      filter: (r) => ['a', 'c'].includes(r.category),
    }) as JsResult[];
    expectSameResults(outputs[1]!.value as NativeResult[], expected);
  });

  test('clauses all apply, prefixes match string values', () => {
    const expected = js.search('ba', {
      prefix: true,
      filter: (r) => r.category === 'a' && String(r.year).startsWith('199'),
    }) as JsResult[];
    expectSameResults(outputs[2]!.value as NativeResult[], expected);
  });

  test('limit keeps the best results, in order', () => {
    const all = js.search('ba', { prefix: true }) as JsResult[];
    const limited = outputs[3]!.value as NativeResult[];
    expect(limited).toHaveLength(5);
    limited.forEach((result, index) =>
      expect(result.score).toBeCloseTo(all[index]!.score, 9)
    );
  });

  test('a filter on the id field', () => {
    const expected = js.search('ba', {
      prefix: true,
      filter: (r) => String(r.id).startsWith('doc-'),
    }) as JsResult[];
    expectSameResults(outputs[4]!.value as NativeResult[], expected);
  });
});

describe('text processing parity', () => {
  test('tokenizer and lowercase match JavaScript on tricky text', () => {
    const options = { fields: ['title', 'text'] };
    const js = new MiniSearchJs(options);
    js.addAll(TRICKY_DOCUMENTS);
    const queries = [
      'istanbul',
      'i̇stanbul',
      'οδος',
      'σας',
      'straße',
      '東京',
      'мир',
      'emoji',
      '😀',
      'ǆemal',
      'cœur',
      'fine',
      'ﬁne',
      'naïve',
      'café',
    ];
    const outputs = runNative(options, [
      { op: 'addAll', documents: TRICKY_DOCUMENTS },
      { op: 'counts' },
      ...queries.map((query) => ({
        op: 'search',
        query,
        options: { prefix: true, fuzzy: 1 },
      })),
    ]);
    expect(outputs[1]!.value).toMatchObject({
      documentCount: js.documentCount,
      termCount: js.termCount,
    });
    queries.forEach((query, index) => {
      const expected = js.search(query, {
        prefix: true,
        fuzzy: 1,
      }) as JsResult[];
      expectSameResults(outputs[index + 2]!.value as NativeResult[], expected);
    });
  });

  test('foldDiacritics matches its JavaScript definition', () => {
    const documents = [
      ...TRICKY_DOCUMENTS,
      ...syntheticDocuments(200, 7).map((d) => ({ ...d, id: `s${d.id}` })),
    ];
    const js = new MiniSearchJs({
      fields: ['title', 'text'],
      processTerm: foldDiacritics,
    });
    js.addAll(documents);
    const queries = [
      'cafe',
      'FACADE',
      'coeur',
      'aero',
      'strasse',
      'i̇stanbul',
      'ce',
      'ca',
      'oeu',
    ];
    const outputs = runNative(
      { fields: ['title', 'text'], processTerm: 'foldDiacritics' },
      [
        { op: 'addAll', documents },
        { op: 'counts' },
        ...queries.map((query) => ({
          op: 'search',
          query,
          options: { prefix: true, fuzzy: 0.2 },
        })),
      ]
    );
    expect(outputs[1]!.value).toMatchObject({
      documentCount: js.documentCount,
      termCount: js.termCount,
    });
    queries.forEach((query, index) => {
      const expected = js.search(query, {
        prefix: true,
        fuzzy: 0.2,
      }) as JsResult[];
      expectSameResults(outputs[index + 2]!.value as NativeResult[], expected);
    });
  });
});

describe('documents', () => {
  test('missing and duplicate ids fail as in MiniSearch, the documents before stay', () => {
    const outputs = runNative(OPTIONS, [
      { op: 'addAll', documents: [{ id: 1, title: 'a' }, { title: 'no id' }] },
      { op: 'addAll', documents: [{ id: 1, title: 'again' }] },
      { op: 'counts' },
      { op: 'has', id: 1 },
      { op: 'has', id: '1' },
    ]);
    expect(outputs[0]!.error).toBe(
      'MiniSearch: document does not have ID field "id"'
    );
    expect(outputs[1]!.error).toBe('MiniSearch: duplicate ID 1');
    expect(outputs[2]!.value).toMatchObject({ documentCount: 1 });
    expect(outputs[3]!.value).toBe(true);
    expect(outputs[4]!.value).toBe(false);
  });

  test('discard then vacuum gives the results of MiniSearch', async () => {
    const js = new MiniSearchJs(OPTIONS);
    js.addAll(DOCUMENTS);
    const discarded = DOCUMENTS.slice(0, 120).map((document) => document.id);
    discarded.forEach((id) => js.discard(id));
    await js.vacuum();
    const outputs = runNative(OPTIONS, [
      { op: 'addAll', documents: DOCUMENTS },
      ...discarded.map((id) => ({ op: 'discard', id })),
      { op: 'counts' },
      { op: 'search', query: 'ba ce', options: { prefix: true, fuzzy: 0.2 } },
      { op: 'vacuum' },
      { op: 'counts' },
      { op: 'has', id: discarded[0] },
      { op: 'stored', id: DOCUMENTS[200]!.id },
    ]);
    const base = discarded.length + 1;
    // Before its vacuum the native termCount already leaves out the terms of discarded documents only
    // (documented): it equals MiniSearch's termCount after its vacuum
    expect(outputs[base]!.value).toEqual({
      documentCount: js.documentCount,
      termCount: js.termCount,
      dirtCount: 120,
    });
    const expected = js.search('ba ce', {
      prefix: true,
      fuzzy: 0.2,
    }) as JsResult[];
    expectSameResults(outputs[base + 1]!.value as NativeResult[], expected);
    expect(outputs[base + 3]!.value).toMatchObject({ dirtCount: 0 });
    expect(outputs[base + 4]!.value).toBe(false);
    expect(outputs[base + 5]!.value).toEqual(
      js.getStoredFields(DOCUMENTS[200]!.id)
    );
  });
});

describe('serialization', () => {
  const js = new MiniSearchJs(OPTIONS);
  js.addAll(DOCUMENTS);
  js.discard(DOCUMENTS[3]!.id);

  test('MiniSearch.loadJSON reads the native toJSON', () => {
    const outputs = runNative(OPTIONS, [
      { op: 'addAll', documents: DOCUMENTS },
      { op: 'discard', id: DOCUMENTS[3]!.id },
      { op: 'toJSON' },
    ]);
    const loaded = MiniSearchJs.loadJSON(
      JSON.stringify(outputs[2]!.value),
      OPTIONS
    );
    expect(loaded.documentCount).toBe(js.documentCount);
    for (const query of ['ba', 'ce di', 'qua']) {
      const expected = js.search(query, { prefix: true, fuzzy: 0.2 });
      const actual = loaded.search(query, { prefix: true, fuzzy: 0.2 });
      expect(actual.map((r) => r.id).sort()).toEqual(
        expected.map((r) => r.id).sort()
      );
    }
  });

  test('the native engine reads MiniSearch JSON, from text or file', () => {
    const json = JSON.stringify(js);
    const path = join(tempDir(), 'index.json');
    writeFileSync(path, json);
    const outputs = runNative(OPTIONS, [
      { op: 'loadJSON', json },
      { op: 'search', query: 'ba ce', options: { prefix: true, fuzzy: 0.2 } },
      { op: 'reset' },
      { op: 'loadJSONFile', path },
      { op: 'counts' },
      { op: 'addAll', documents: [{ id: 'new', title: 'bacedi' }] },
      { op: 'search', query: 'bacedi' },
    ]);
    expect(outputs[0]!.ok).toBe(true);
    expectSameResults(
      outputs[1]!.value as NativeResult[],
      js.search('ba ce', { prefix: true, fuzzy: 0.2 }) as JsResult[],
      OPTIONS.storeFields
    );
    expect(outputs[4]!.value).toMatchObject({
      documentCount: js.documentCount,
    });
    js.add({ id: 'new', title: 'bacedi' });
    expectSameResults(
      outputs[6]!.value as NativeResult[],
      js.search('bacedi') as JsResult[]
    );
    js.discard('new');
  });

  test('a snapshot gives the same results, and refuses other options', () => {
    const path = join(tempDir(), 'index.snapshot');
    const steps = [
      { op: 'addAll', documents: DOCUMENTS },
      { op: 'save', path },
      { op: 'reset' },
      { op: 'load', path },
      { op: 'counts' },
      { op: 'search', query: 'ba ce', options: { prefix: true, fuzzy: 0.2 } },
      { op: 'addAll', documents: [{ id: 'after', title: 'qua' }] },
      { op: 'search', query: 'qua' },
    ];
    const outputs = runNative(OPTIONS, steps);
    const fresh = new MiniSearchJs(OPTIONS);
    fresh.addAll(DOCUMENTS);
    expect(outputs[3]!.ok).toBe(true);
    expect(outputs[4]!.value).toMatchObject({
      documentCount: fresh.documentCount,
      termCount: fresh.termCount,
    });
    expectSameResults(
      outputs[5]!.value as NativeResult[],
      fresh.search('ba ce', { prefix: true, fuzzy: 0.2 }) as JsResult[],
      OPTIONS.storeFields
    );
    fresh.add({ id: 'after', title: 'qua' });
    expectSameResults(
      outputs[7]!.value as NativeResult[],
      fresh.search('qua') as JsResult[]
    );

    const mismatch = runNative({ fields: ['title'] }, [{ op: 'load', path }]);
    expect(mismatch[0]!.error).toMatch(/other options/);
  });

  test('a corrupt snapshot fails cleanly', () => {
    const path = join(tempDir(), 'corrupt.snapshot');
    writeFileSync(path, Buffer.alloc(4096, 7));
    const outputs = runNative(OPTIONS, [{ op: 'load', path }]);
    expect(outputs[0]!.ok).toBe(false);
  });
});

describe('files', () => {
  test('keyed and array files, with extra fields', () => {
    const dir = tempDir();
    const keyed = Object.fromEntries(
      PLANTS.filter((plant) => plant.kind === 'species').map(
        ({ name, commonNames }) => [name, { commonNames }]
      )
    );
    writeFileSync(join(dir, 'species.json'), JSON.stringify(keyed));
    const genera = PLANTS.filter((plant) => plant.kind === 'genus').map(
      ({ name }) => ({ name })
    );
    writeFileSync(join(dir, 'genera.json'), JSON.stringify(genera));
    const options = {
      fields: ['name', 'commonNames'],
      idField: 'name',
      storeFields: ['kind', 'commonNames'],
      processTerm: 'foldDiacritics',
    };
    const outputs = runNative(options, [
      {
        op: 'addAllFromFile',
        path: join(dir, 'species.json'),
        layout: 'keyed',
        extraFields: { kind: 'species' },
      },
      {
        op: 'addAllFromFile',
        path: join(dir, 'genera.json'),
        extraFields: { kind: 'genus' },
      },
      { op: 'search', query: 'chene', options: { prefix: true } },
      {
        op: 'search',
        query: 'quercus',
        options: { filter: { field: 'kind', in: ['genus'] } },
      },
      { op: 'search', query: 'pisenlit', options: { fuzzy: 0.2 } },
      {
        op: 'search',
        query: 'quer',
        options: {
          prefix: true,
          filter: { field: 'name', prefix: ['Quercus '] },
        },
      },
      { op: 'addAllFromFile', path: join(dir, 'missing.json') },
    ]);
    expect(outputs[0]!.value).toBe(10);
    expect(outputs[1]!.value).toBe(2);
    const chene = outputs[2]!.value as NativeResult[];
    expect(chene.map((r) => r.id)).toEqual(
      expect.arrayContaining([
        'Quercus robur L.',
        'Quercus ilex L.',
        'Quercus pubescens Willd.',
      ])
    );
    expect(chene[0]!.stored).toMatchObject({ kind: 'species' });
    expect((outputs[3]!.value as NativeResult[]).map((r) => r.id)).toEqual([
      'Quercus',
    ]);
    expect((outputs[4]!.value as NativeResult[])[0]!.id).toBe(
      'Taraxacum officinale F.H.Wigg.'
    );
    expect(
      (outputs[5]!.value as NativeResult[]).map((r) => r.id).sort()
    ).toEqual([
      'Quercus ilex L.',
      'Quercus pubescens Willd.',
      'Quercus robur L.',
    ]);
    expect(outputs[6]!.ok).toBe(false);
  });
});

describe('MiniSearch semantics that the review caught', () => {
  test('result terms come in the order of Object.keys(match)', () => {
    const js = new MiniSearchJs(OPTIONS);
    js.addAll(DOCUMENTS);
    const queries = ['ba 42', '42 ce', 'ce ba di 42'];
    const outputs = runNative(OPTIONS, [
      { op: 'addAll', documents: DOCUMENTS },
      ...queries.map((query) => ({ op: 'search', query })),
    ]);
    queries.forEach((query, index) => {
      const expected = new Map(
        js
          .search(query)
          .map((result) => [JSON.stringify(result.id), result.terms])
      );
      for (const result of outputs[index + 1]!.value as NativeResult[]) {
        expect(result.terms).toEqual(expected.get(JSON.stringify(result.id)));
      }
    });
  });

  test('query objects combine with OR unless the call or the object says otherwise', () => {
    const options = {
      ...OPTIONS,
      searchOptions: { combineWith: 'AND' as const },
    };
    const js = new MiniSearchJs(options);
    js.addAll(DOCUMENTS);
    const queries = [
      { queries: ['ba', 'ce'] },
      { queries: ['ba ce', 'di'] },
      { combineWith: 'AND', queries: ['ba', { queries: ['ce', 'di'] }] },
      // An own undefined (null in JSON) combineWith falls back to OR, under an AND parent too
      {
        combineWith: 'AND',
        queries: ['ba', { combineWith: null, queries: ['ce', 'di'] }],
      },
    ];
    const outputs = runNative(options, [
      { op: 'addAll', documents: DOCUMENTS },
      ...queries.map((query) => ({ op: 'search', query })),
      { op: 'search', query: queries[0], options: { combineWith: 'AND' } },
    ]);
    // JSON null is how the wrapper sends an own undefined: MiniSearch gets the undefined back
    const toJs = (value: unknown): unknown => {
      if (Array.isArray(value)) {
        return value.map(toJs);
      }
      if (value !== null && typeof value === 'object') {
        return Object.fromEntries(
          Object.entries(value).map(([key, item]) => [
            key,
            item === null ? undefined : toJs(item),
          ])
        );
      }
      return value;
    };
    queries.forEach((query, index) => {
      expectSameResults(
        outputs[index + 1]!.value as NativeResult[],
        js.search(toJs(query) as never) as JsResult[]
      );
    });
    expectSameResults(
      outputs[queries.length + 1]!.value as NativeResult[],
      js.search(queries[0] as never, { combineWith: 'AND' }) as JsResult[]
    );
  });

  test('weights replace the index ones as a whole, null restores a default, fields count once', () => {
    const options = {
      ...OPTIONS,
      searchOptions: { weights: { fuzzy: 0.1, prefix: 0.9 }, fuzzy: 0.3 },
    };
    const js = new MiniSearchJs(options);
    js.addAll(DOCUMENTS);
    const outputs = runNative(options, [
      { op: 'addAll', documents: DOCUMENTS },
      {
        op: 'search',
        query: 'bace',
        options: { prefix: true, weights: { fuzzy: 0.2 } },
      },
      { op: 'search', query: 'bace', options: { prefix: true, fuzzy: null } },
      { op: 'search', query: 'ba', options: { fields: ['title', 'title'] } },
    ]);
    expectSameResults(
      outputs[1]!.value as NativeResult[],
      js.search('bace', {
        prefix: true,
        weights: { fuzzy: 0.2 } as never,
      }) as JsResult[]
    );
    expectSameResults(
      outputs[2]!.value as NativeResult[],
      js.search('bace', { prefix: true, fuzzy: undefined }) as JsResult[]
    );
    expectSameResults(
      outputs[3]!.value as NativeResult[],
      js.search('ba', { fields: ['title', 'title'] }) as JsResult[]
    );
  });

  test('an empty where list matches nothing', () => {
    const outputs = runNative(OPTIONS, [
      { op: 'addAll', documents: DOCUMENTS },
      {
        op: 'search',
        query: 'ba',
        options: { filter: { field: 'category', in: [] } },
      },
      {
        op: 'search',
        query: 'ba',
        options: { filter: { field: 'category', prefix: [] } },
      },
      { op: 'search', query: 'ba', options: { filter: { field: 'category' } } },
    ]);
    expect(outputs[1]!.value).toEqual([]);
    expect(outputs[2]!.value).toEqual([]);
    expect((outputs[3]!.value as NativeResult[]).length).toBeGreaterThan(0);
  });

  test('discarding from a loaded MiniSearch index updates the field lengths as MiniSearch does', async () => {
    const options = { fields: ['title', 'text'] };
    const documents = [
      { id: 1, title: 'a b', text: 'x' },
      { id: 2, text: 'y' },
      { id: 3, title: 'c', text: 'z' },
      { id: 4, title: 'a', text: 'x y' },
    ];
    const source = new MiniSearchJs(options);
    source.addAll(documents);
    const json = JSON.stringify(source);
    const js = MiniSearchJs.loadJSON(json, options);
    js.discard(2);
    await js.vacuum();
    const outputs = runNative(options, [
      { op: 'loadJSON', json },
      { op: 'discard', id: 2 },
      { op: 'vacuum' },
      { op: 'search', query: 'a x' },
    ]);
    expectSameResults(
      outputs[3]!.value as NativeResult[],
      js.search('a x') as JsResult[]
    );
  });

  test('an id with a lone surrogate can be found and discarded', () => {
    const outputs = runNative(OPTIONS, [
      { op: 'addAll', documents: [{ id: '\uD800', title: 'oak' }] },
      // The id text JavaScript sends: JSON.stringify escapes the lone surrogate
      { op: 'has', idJson: JSON.stringify('\uD800') },
      { op: 'discard', idJson: JSON.stringify('\uD800') },
      { op: 'has', idJson: JSON.stringify('\uD800') },
    ]);
    expect(outputs[1]!.value).toBe(true);
    expect(outputs[2]!.ok).toBe(true);
    expect(outputs[3]!.value).toBe(false);
  });

  test('a snapshot records its id field, and keeps the extra fields of a loaded index', () => {
    const dir = tempDir();
    const path = join(dir, 'index.snapshot');
    const saved = runNative(OPTIONS, [
      { op: 'addAll', documents: DOCUMENTS.slice(0, 10) },
      { op: 'save', path },
    ]);
    expect(saved[1]!.ok).toBe(true);
    const otherIdField = runNative({ ...OPTIONS, idField: 'title' }, [
      { op: 'load', path },
    ]);
    expect(otherIdField[0]!.error).toMatch(/other options/);

    // A MiniSearch index with more fields than the options: loads, saves, loads again
    const wide = new MiniSearchJs({ fields: ['title', 'text', 'tags'] });
    wide.addAll(DOCUMENTS.slice(0, 10));
    const narrowOptions = { fields: ['title'] };
    const widePath = join(dir, 'wide.snapshot');
    const outputs = runNative(narrowOptions, [
      { op: 'loadJSON', json: JSON.stringify(wide) },
      { op: 'save', path: widePath },
      { op: 'reset' },
      { op: 'load', path: widePath },
      { op: 'addAll', documents: [{ id: 'new', title: 'zzz', text: 'yyy' }] },
      { op: 'search', query: 'yyy', options: { fields: ['text'] } },
      { op: 'search', query: 'zzz' },
    ]);
    expect(outputs[3]!.ok).toBe(true);
    // As MiniSearch, only the fields of the options are indexed for a new document
    expect(outputs[5]!.value).toEqual([]);
    expect((outputs[6]!.value as NativeResult[]).map((r) => r.id)).toEqual([
      'new',
    ]);
  });

  test('huge fuzzy distances are capped instead of allocating', () => {
    const outputs = runNative(OPTIONS, [
      { op: 'addAll', documents: DOCUMENTS },
      { op: 'search', query: 'bacedi', options: { fuzzy: 1e12 } },
      {
        op: 'search',
        query: 'bacedi',
        options: { fuzzy: 2, fuzzyMinLength: 1e12 },
      },
      {
        op: 'search',
        query: 'x'.repeat(5000),
        options: { fuzzy: 0.2, maxFuzzy: 1e300 },
      },
    ]);
    expect(outputs[1]!.ok).toBe(true);
    expect((outputs[1]!.value as NativeResult[]).length).toBeGreaterThan(0);
    expect(outputs[2]!.ok).toBe(true);
    expect(outputs[3]!.ok).toBe(true);
  });

  test('the final sigma rule looks through combining marks, as toLowerCase does', () => {
    const documents = [
      { id: 1, title: 'ΑΥΤΌΣ ΑΣ́Β' },
      { id: 2, title: 'ΟΔΟΣ' },
    ];
    const js = new MiniSearchJs({ fields: ['title'] });
    js.addAll(documents);
    const queries = ['αυτός', 'ας́β', 'οδος'];
    const outputs = runNative({ fields: ['title'] }, [
      { op: 'addAll', documents },
      ...queries.map((query) => ({ op: 'search', query })),
    ]);
    queries.forEach((query, index) => {
      expectSameResults(
        outputs[index + 1]!.value as NativeResult[],
        js.search(query) as JsResult[]
      );
    });
  });
});
