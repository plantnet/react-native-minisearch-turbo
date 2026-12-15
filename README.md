# react-native-minisearch-turbo

[![npm](https://img.shields.io/npm/v/react-native-minisearch-turbo.svg)](https://www.npmjs.com/package/react-native-minisearch-turbo)
[![CI](https://github.com/plantnet/react-native-minisearch-turbo/actions/workflows/ci.yml/badge.svg)](https://github.com/plantnet/react-native-minisearch-turbo/actions/workflows/ci.yml)
[![License: MIT](https://img.shields.io/badge/license-MIT-blue.svg)](LICENSE)
![Platforms: iOS | Android](https://img.shields.io/badge/platforms-iOS%20%7C%20Android-lightgrey.svg)

Full-text search for React Native, native and fast. A C++ port of [MiniSearch](https://github.com/lucaong/minisearch)
running on iOS and Android through a Turbo Module: the same API, the same scores, the same serialized index,
plus a binary snapshot that loads in under a millisecond.

Built for [Pl@ntNet](https://plantnet.org), whose app searches 83,000 plant species offline as the user types.

## Built on MiniSearch

This library is a reimplementation of **[MiniSearch](https://github.com/lucaong/minisearch)** by
**[Luca Ongaro](https://github.com/lucaong)**, a tiny and powerful in-memory full-text search engine for
JavaScript. Its API, its BM25+ scoring, its query language and its JSON index format are MiniSearch's, and
the test suite checks every result against MiniSearch itself. All credit for the design goes to MiniSearch
and its contributors: if you do not need native performance, use MiniSearch directly.

The idea of a native port with a thin JavaScript boundary comes from the discussion of a
[Rust + WebAssembly port](https://github.com/lucaong/minisearch/issues/313) in the MiniSearch repository, and
from [minisearch-wasm](https://github.com/epoyraz/minisearch-wasm) by [Enes Poyraz](https://github.com/epoyraz).

> This is an independent project. It is not affiliated with or endorsed by MiniSearch or its author.

## Features

- **MiniSearch's search**: prefix and fuzzy search, field boosting, BM25+ ranking, `AND` / `OR` / `AND_NOT`
  query trees, auto-suggestions, scored as MiniSearch 7.2 scores them (to 1e-9).
- **MiniSearch's JSON index format, both ways**: an index built with MiniSearch in Node or in a browser loads
  here, and `toJSON()` loads in MiniSearch.
- **Binary snapshots**, memory-mapped and used in place: no parsing, no copy, loaded in under a millisecond.
- **Off the JS thread**: a JSON file is read and indexed on a native background thread without ever reaching
  JavaScript. Snapshots load and save there too.
- **Native filters and top-k**: `where` filters on stored fields and `limit` run in C++, so only the results
  you show cross to JavaScript.
- **No dependency**: plain C++20 shared by iOS and Android, with its own JSON parser and Unicode tables.

## Performance

[Pl@ntNet](https://plantnet.org)'s world flora in French: 83,387 species, an 18.4 MB JSON file, release
builds.

|                                    | Before: JSON file and substring scan in JavaScript | This library                                  |
| ---------------------------------- | -------------------------------------------------- | --------------------------------------------- |
| Load, first search (iOS simulator) | 327 ms (read and `JSON.parse`)                     | 0.9 ms (snapshot)                             |
| One search (iOS simulator)         | 426–441 ms                                         | 0.2–4.3 ms, typos included                    |
| Memory (iOS simulator)             | +148 MB                                            | +8 MB                                         |
| Index the file, once               | —                                                  | 275 ms (iOS), 360 ms (Android), native thread |

Against MiniSearch 7.2 in Chrome 158 on the same Mac (Apple M3 Pro), same file and queries:

|                               | MiniSearch in Chrome    | This library, native  |
| ----------------------------- | ----------------------- | --------------------- |
| Index the 18.4 MB file        | 350–380 ms              | 204–219 ms            |
| Load the saved index          | 116–118 ms (`loadJSON`) | 0.7–0.9 ms (snapshot) |
| JS heap with the index loaded | 58 MB                   | none: native memory   |
| One search, exact prefix      | 0–0.4 ms                | 0–0.11 ms             |
| One search, `fuzzy: 0.2`      | 0–0.6 ms                | 0.09–0.38 ms          |

The native search times exclude turning the hits into JavaScript objects, which MiniSearch's include: that
conversion grows with the number of hits, so pass `limit`.

## Requirements

- React Native 0.76 or later, with the New Architecture (Turbo Modules)
- The iOS and Android minimum versions of your React Native version

## Installation

```sh
npm install react-native-minisearch-turbo
cd ios && pod install
```

Expo Go cannot load native code: use a development build.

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

## API

|                                                                           |                                                                                               |
| ------------------------------------------------------------------------- | --------------------------------------------------------------------------------------------- |
| `new MiniSearch(options)`                                                 | Creates an index. Same options as MiniSearch, see [Differences](#differences-with-minisearch) |
| `add`, `addAll`                                                           | Adds documents on the JS thread                                                               |
| `addAllAsync(documents)`, `addAllFromFile(path, { layout, extraFields })` | Adds documents on the native thread                                                           |
| `discard`, `discardAll`, `remove`, `removeAll`, `replace`                 | Removes or replaces documents                                                                 |
| `vacuum()`, `isVacuuming`, `dirtCount`, `dirtFactor`                      | Cleans up the terms of removed documents                                                      |
| `search(query, options)`, `searchAsync(query, options)`                   | Searches, with `where` and `limit` on top of MiniSearch's options                             |
| `autoSuggest(query, options)`                                             | Suggestions, as in MiniSearch                                                                 |
| `has(id)`, `getStoredFields(id)`, `documentCount`, `termCount`            | Reads the index                                                                               |
| `toJSON()`, `toJSONString()`                                              | MiniSearch's JSON format                                                                      |
| `MiniSearch.loadJSON`, `loadJSONAsync`, `loadJSONFile`                    | Loads MiniSearch's JSON format                                                                |
| `saveSnapshot(path)`, `MiniSearch.loadSnapshot(path, options)`            | Binary snapshot, memory-mapped                                                                |
| `release()`, `isReleased`                                                 | Frees the native memory: an index is not garbage collected                                    |

The [MiniSearch documentation](https://lucaong.github.io/minisearch/) describes the options and the query
language in detail.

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
  terms with a Levenshtein matrix whose rows are reused between terms sharing a prefix, and gallops past
  every term under a prefix as soon as it cannot match.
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

Contributions are welcome. See the [development workflow](CONTRIBUTING.md#development-workflow), how to
[send a pull request](CONTRIBUTING.md#sending-a-pull-request) and the [code of conduct](CODE_OF_CONDUCT.md).

`yarn test` compiles the C++ engine for the host (`c++`, or `$CXX`) and runs it against MiniSearch on the
same documents and queries.

The codegen output of the Turbo Module spec (`ios/generated`, `android/generated`) is committed: a pure C++
module has no Gradle project to generate it in the app. Run `yarn prepare` after changing
`src/NativeMinisearchTurbo.ts`; CI checks it is up to date.

## License

[MIT](LICENSE) © Pl@ntNet.

MiniSearch, whose design, scoring and index format this library reimplements, is
[MIT](https://github.com/lucaong/minisearch/blob/master/LICENSE.txt) © Luca Ongaro.
