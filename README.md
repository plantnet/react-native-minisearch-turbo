# react-native-minisearch-turbo

Full-text search for React Native, in C++: the API, the scores and the serialized index of
[MiniSearch](https://github.com/lucaong/minisearch), run natively on iOS and Android through a Turbo
Module, with a binary snapshot that loads in a millisecond.

- **Prefix and fuzzy search, field boosting, BM25+ ranking, AND / OR / AND_NOT query trees**, scored as
  MiniSearch 7.2 scores them (checked against MiniSearch itself in the test suite, to 1e-9).
- **MiniSearch's JSON index format**, both ways: an index built with MiniSearch in Node or in a browser
  loads here, and `toJSON()` loads in MiniSearch.
- **A binary snapshot**, memory-mapped and used in place: no parsing, no copy.
- **Off the JS thread**: documents are read from a JSON file and indexed on a native background thread
  without ever reaching JavaScript. Searches are synchronous and take about a millisecond on an index of
  80,000 documents.

> This is an independent native reimplementation. It is not affiliated with or endorsed by the MiniSearch
> project.

Requires the New Architecture (React Native 0.76 or later).

## Installation

```sh
npm install react-native-minisearch-turbo
cd ios && pod install
```

## Usage

```ts
import MiniSearch from 'react-native-minisearch-turbo';

const index = new MiniSearch({
  fields: ['name', 'commonNames'],
  idField: 'name',
  storeFields: ['kind', 'commonNames'],
  processTerm: 'foldDiacritics', // é → e, œ → oe: "chene" finds "Chêne"
  searchOptions: { prefix: true, fuzzy: 0.2, boost: { name: 2 } },
});

// Small sets: on the JS thread, as in MiniSearch
index.addAll([
  {
    name: 'Quercus robur L.',
    commonNames: ['Chêne pédonculé'],
    kind: 'species',
  },
]);

// Large sets: read and indexed natively, on a background thread
await index.addAllFromFile(`${dir}/species.json`, {
  layout: 'keyed',
  extraFields: { kind: 'species' },
});

const results = index.search('chene ped', {
  combineWith: 'AND',
  where: { field: 'kind', in: ['species'] }, // native filter on a stored field
  limit: 20, // native top-k: only 20 result objects are created
});
// [{ id: 'Quercus robur L.', score: 12.3, terms: [...], queryTerms: [...], match: {...}, kind: 'species', ... }]

// Save once, then load in about a millisecond
await index.saveSnapshot(`${dir}/species.index`);
const loaded = await MiniSearch.loadSnapshot(
  `${dir}/species.index`,
  sameOptions
);

// Native memory is not garbage collected: release an index you no longer use
index.release();
```

`keyed` reads files shaped `{ "<id>": { ...fields } }`, each key being the id of its document; `array`
(the default) reads `[{ "id": ..., ...fields }]`.

## Differences with MiniSearch

JavaScript callbacks cannot run on the native threads. The engine offers declarative stand-ins instead,
and refuses the callbacks with a clear error:

| MiniSearch                                           | Here                                                                                                                                            |
| ---------------------------------------------------- | ----------------------------------------------------------------------------------------------------------------------------------------------- |
| `processTerm` function                               | `processTerm: 'lowercase'` (default, as MiniSearch), `'foldDiacritics'`, `'none'`                                                               |
| `tokenize` function                                  | MiniSearch's default tokenizer only (`/[\n\r\p{Z}\p{P}]+/u`)                                                                                    |
| `prefix: (term, i, terms) => i === terms.length - 1` | `prefix: 'last'`                                                                                                                                |
| `fuzzy` function                                     | `fuzzy` number or boolean, plus `fuzzyMinLength`                                                                                                |
| `filter` callback                                    | `where: { field, in?, prefix? }` (native, before `limit`; an empty list matches nothing); `filter` still works, in JavaScript, after the search |
| `extractField`, `stringifyField`                     | Fields are read as `document[field]`, arrays joined as `Array#toString`                                                                         |
| `boostDocument`, `boostTerm`, `logger`, `autoVacuum` | Not supported; `vacuum()` is explicit                                                                                                           |
| `MiniSearch.loadJSON`                                | Same, plus `loadJSONAsync` and `loadJSONFile` off the JS thread                                                                                 |
| `remove(document)`                                   | Same, but like `discard`: the document's terms go at the next `vacuum()` and it counts in `dirtCount`                                           |
| —                                                    | `limit`, `addAllFromFile`, `saveSnapshot` / `loadSnapshot`, `searchAsync`, `release`                                                            |

Other notes:

- Results are the same as MiniSearch's, with the same scores. Results of equal score can come in another
  order, and so can the terms a prefix or fuzzy search expanded to.
- After `discard`, MiniSearch scores some documents with stale counts until it vacuums; this engine
  never does, so results match MiniSearch's after a vacuum. Likewise `termCount` only counts the terms of
  documents in the index, where MiniSearch also counts those of discarded documents until it vacuums.
- Documents cross to the engine as JSON: a `Date` is indexed as `Date#toString()` (as MiniSearch does) but
  stored as that string, and `NaN`, `Infinity` and `BigInt` values as their text.
- `where` and `limit` apply to the whole search, not to a query object (refused there). `autoSuggest` groups
  every matching document, whatever the index `limit`; a `limit` passed to `autoSuggest` keeps that many
  suggestions.
- A fuzzy edit distance is capped at 255, and query terms longer than 256 characters are only matched
  exactly or by prefix.
- `foldDiacritics` lowercases, strips the accents a canonical decomposition puts in U+0300–U+036F, and
  spells out æ, œ, ø, ß, ł, đ, ð, þ, ı and ς. It applies to both indexed text and queries.
- Unicode tables (separators, lowercase, folding) come from the JavaScript engine's own data:
  `node scripts/generate-unicode-tables.mjs` regenerates them.

## Threads

Async methods run on one background thread per module, in the order they were called. A read (`search`,
`has`, `getStoredFields`, the counts) sees every write that returned before it.

- `has`, `getStoredFields` and the counts answer at once, even right after `add` or `discard`. The first
  `search` after sync writes builds the searchable copy of the whole index: add documents in batches
  (`addAll`, `addAllAsync`, `addAllFromFile`) rather than searching between single adds.
- A sync write (`add`, `discard`, `removeAll`) waits for a background write running on the same index.
- A snapshot is read in place: never rewrite the file of a loaded snapshot in place (a truncated mapping
  crashes the app with SIGBUS). Write the new one elsewhere and rename it, as `saveSnapshot` does.
- The first `where` search on a field reads that field for every document once, then reuses it until the
  next write.

## How it works

The engine is plain C++20 (`cpp/core`), shared by iOS and Android, with no dependency: its own JSON
parser, Unicode tables and binary format.

- Terms are kept sorted, so a prefix is a range found by binary search. Fuzzy search walks the sorted
  terms with a Levenshtein matrix whose rows are reused between terms sharing a prefix, and skips every
  term under a prefix as soon as it cannot match.
- A write builds a new immutable copy of the index and publishes it; a search reads the copy current
  when it starts.
- The snapshot is that immutable copy written to disk: a header, then 8-byte aligned arrays (terms,
  posting lists, field lengths, ids, stored fields). Loading maps the file and checks every offset, so a
  corrupt file fails with an error instead of reading out of bounds.
- Results cross to JavaScript as objects built natively, for the `limit` best results only.

The JavaScript ↔ native boundary follows the lesson of
[minisearch-wasm](https://github.com/epoyraz/minisearch-wasm): do all the work natively, cross the boundary
as little as possible.

## Contributing

- [Development workflow](CONTRIBUTING.md#development-workflow)
- [Sending a pull request](CONTRIBUTING.md#sending-a-pull-request)
- [Code of conduct](CODE_OF_CONDUCT.md)

`yarn test` compiles the C++ engine for the host (`c++`, or `$CXX`) and runs it against MiniSearch on the
same documents and queries.

The codegen output of the Turbo Module spec (`ios/generated`, `android/generated`) is committed: a pure C++
module has no Gradle project to generate it in the app. Run `yarn prepare` after changing
`src/NativeMinisearchTurbo.ts`; CI checks it is up to date.

## License

MIT. MiniSearch is © Luca Ongaro, MIT.
