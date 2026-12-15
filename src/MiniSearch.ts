import NativeMinisearchTurbo from './NativeMinisearchTurbo';
import type { Spec } from './NativeMinisearchTurbo';
import type {
  AddAllFromFileOptions,
  Options,
  Query,
  SearchOptions,
  SearchResult,
  Suggestion,
} from './types';

type NativeSearchOutput<T> = { results: SearchResult<T>[]; total: number };

const WILDCARD: unique symbol = Symbol('*');
const WILDCARD_JSON = { $wildcard: true };

const CALLBACK_OPTIONS = [
  'tokenize',
  'extractField',
  'stringifyField',
  'logger',
  'boostDocument',
  'boostTerm',
] as const;

const DEFAULT_AUTO_SUGGEST_OPTIONS: SearchOptions = {
  combineWith: 'AND',
  prefix: 'last',
};

const LINKING_ERROR =
  "MiniSearch: the native module of 'react-native-minisearch-turbo' is not available. It needs the New " +
  'Architecture: rebuild the app after installing the package (pod install on iOS).';

/** The native module, looked up on use so that importing the package never throws (Jest, web) */
const native = (): Spec => {
  if (NativeMinisearchTurbo == null) {
    throw new Error(LINKING_ERROR);
  }
  return NativeMinisearchTurbo;
};

/** Ids cross as JSON text, converted as in documents; undefined when the value has no JSON form */
const idJsonOf = (id: unknown): string | undefined =>
  JSON.stringify(id, documentReplacer);

const toIdJson = (id: unknown): string => {
  const json = idJsonOf(id);
  if (json === undefined) {
    throw new TypeError(`MiniSearch: invalid document id ${String(id)}`);
  }
  return json;
};

/**
 * Documents cross as JSON: values JSON cannot hold are turned into the text MiniSearch's default
 * stringifyField would index (Date#toString, "NaN", "Infinity", BigInt digits)
 */
function documentReplacer(
  this: Record<string, unknown>,
  key: string,
  value: unknown
): unknown {
  const original = this[key];
  if (original instanceof Date) {
    return original.toString();
  }
  if (typeof original === 'number' && !Number.isFinite(original)) {
    return String(original);
  }
  if (typeof original === 'bigint') {
    return original.toString();
  }
  return value;
}

/**
 * Options cross as JSON: an explicit undefined becomes null, which the engine reads as "the default", as
 * MiniSearch's object spread does, and ±Infinity the largest finite number
 */
const optionsReplacer = (_key: string, value: unknown): unknown => {
  if (value === undefined) {
    return null;
  }
  if (value === Infinity || value === -Infinity) {
    return value > 0 ? Number.MAX_VALUE : -Number.MAX_VALUE;
  }
  return value;
};

const encodeOptions = (options: unknown): string =>
  JSON.stringify(options, optionsReplacer);
const encodeDocuments = (documents: unknown): string =>
  JSON.stringify(documents, documentReplacer);

const rejectCallbacks = (options: object, where: string): void => {
  for (const name of CALLBACK_OPTIONS) {
    if (name in options) {
      throw new TypeError(
        `MiniSearch: "${name}" ${where} is a JavaScript callback, which the native engine cannot run`
      );
    }
  }
  const record = options as Record<string, unknown>;
  for (const name of ['prefix', 'fuzzy', 'processTerm'] as const) {
    if (typeof record[name] === 'function') {
      throw new TypeError(
        `MiniSearch: "${name}" ${where} cannot be a function with the native engine`
      );
    }
  }
};

/** Search options as the native engine reads them: no callbacks, `where` sent as `filter` */
const toNativeOptions = (
  options: SearchOptions<never> | undefined
): Record<string, unknown> => {
  if (options == null) {
    return {};
  }
  rejectCallbacks(options, 'in the search options');
  const { where, ...rest } = options;
  // The JavaScript filter runs after the native search: the native engine reads `where` as its filter
  delete rest.filter;
  return 'where' in options ? { ...rest, filter: where } : rest;
};

const queryToJson = (query: Query<never>): unknown => {
  if (query === WILDCARD) {
    return WILDCARD_JSON;
  }
  if (typeof query === 'symbol') {
    throw new TypeError('MiniSearch: unknown query symbol');
  }
  if (typeof query === 'string') {
    return query;
  }
  const { queries, ...options } = query;
  if ('where' in options || 'limit' in options) {
    throw new TypeError(
      'MiniSearch: "where" and "limit" apply to the whole search: pass them in the search options, not in a query object'
    );
  }
  return {
    ...toNativeOptions(options),
    queries: queries.map((subquery) => queryToJson(subquery as Query<never>)),
  };
};

const byScore = (a: { score: number }, b: { score: number }): number =>
  b.score - a.score;

/**
 * A MiniSearch index living in native memory: same options, scores and results as MiniSearch, with
 * native term processors and filters in place of JavaScript callbacks. Call `release()` when done.
 */
export default class MiniSearch<T = Record<string, unknown>> {
  /** Matches every document: search(MiniSearch.wildcard) */
  static readonly wildcard: typeof WILDCARD = WILDCARD;

  private readonly options: Options<T>;
  private handle: number | null;
  private pendingVacuums = 0;

  private get idField(): string {
    return this.options.idField ?? 'id';
  }

  constructor(options: Options<T>) {
    if (options == null || options.fields == null) {
      throw new Error('MiniSearch: option "fields" must be provided');
    }
    rejectCallbacks(options, 'option');
    this.options = options;
    // autoSuggestOptions only matter to autoSuggest, in JavaScript
    const { searchOptions, ...rest } = options;
    delete rest.autoSuggestOptions;
    this.handle = native().createIndex(
      encodeOptions({
        ...rest,
        searchOptions: toNativeOptions(
          searchOptions as SearchOptions<never> | undefined
        ),
      })
    );
  }

  private get nativeHandle(): number {
    if (this.handle === null) {
      throw new Error('MiniSearch: this index was released');
    }
    return this.handle;
  }

  /** Frees the native memory of the index. It cannot be used afterwards. */
  release(): void {
    if (this.handle !== null) {
      native().releaseIndex(this.handle);
      this.handle = null;
    }
  }

  get isReleased(): boolean {
    return this.handle === null;
  }

  add(document: T): void {
    this.addAll([document]);
  }

  /** Adds documents on the JS thread: fine for a few, prefer addAllAsync or addAllFromFile for many */
  addAll(documents: readonly T[]): void {
    native().addAll(this.nativeHandle, encodeDocuments(documents));
  }

  /** Adds documents on the native background thread */
  addAllAsync(documents: readonly T[]): Promise<void> {
    return native().addAllAsync(this.nativeHandle, encodeDocuments(documents));
  }

  /**
   * Reads and indexes the documents of a JSON file on the native background thread, without the
   * documents ever reaching JavaScript. Resolves with the number of documents added.
   */
  addAllFromFile(
    path: string,
    { layout = 'array', extraFields }: AddAllFromFileOptions = {}
  ): Promise<number> {
    return native().addAllFromFile(
      this.nativeHandle,
      path,
      layout,
      extraFields ? JSON.stringify(extraFields) : ''
    );
  }

  /** Removes a document from the results at once. Its data is freed; its terms go at the next vacuum. */
  discard(id: unknown): void {
    native().discard(this.nativeHandle, toIdJson(id));
  }

  discardAll(ids: readonly unknown[]): void {
    for (const id of ids) {
      this.discard(id);
    }
  }

  /** Removes a document, found by its id. Like discard, its terms go at the next vacuum. */
  remove(document: T): void {
    const id = (document as Record<string, unknown>)[this.idField];
    if (id == null) {
      throw new Error(
        `MiniSearch: document does not have ID field "${this.idField}"`
      );
    }
    this.discard(id);
  }

  /** Removes the given documents, or all of them when called with no argument */
  removeAll(documents?: readonly T[]): void {
    if (documents) {
      for (const document of documents) {
        this.remove(document);
      }
      return;
    }
    // removeAll(undefined) is refused, as in MiniSearch: it would silently wipe the index
    if (arguments.length > 0) {
      throw new Error(
        'Expected documents to be present. Omit the argument to remove all documents.'
      );
    }
    native().removeAll(this.nativeHandle);
  }

  /** Replaces the document with the same id */
  replace(document: T): void {
    const id = (document as Record<string, unknown>)[this.idField];
    this.discard(id);
    this.add(document);
  }

  /** Drops the terms of discarded documents, on the native background thread */
  vacuum(): Promise<void> {
    this.pendingVacuums += 1;
    return native()
      .vacuum(this.nativeHandle)
      .finally(() => {
        this.pendingVacuums -= 1;
      });
  }

  /** True while a vacuum started by vacuum() runs: none is ever implicit */
  get isVacuuming(): boolean {
    return this.pendingVacuums > 0;
  }

  get dirtFactor(): number {
    const { documentCount, dirtCount } = native().getCounts(this.nativeHandle);
    return dirtCount / (1 + documentCount + dirtCount);
  }

  has(id: unknown): boolean {
    const idJson = idJsonOf(id);
    return idJson !== undefined && native().has(this.nativeHandle, idJson);
  }

  getStoredFields(id: unknown): Record<string, unknown> | undefined {
    const idJson = idJsonOf(id);
    if (idJson === undefined) {
      return undefined;
    }
    const json = native().getStoredFields(this.nativeHandle, idJson);
    return json == null ? undefined : JSON.parse(json);
  }

  get documentCount(): number {
    return native().getCounts(this.nativeHandle).documentCount;
  }

  get termCount(): number {
    return native().getTermCount(this.nativeHandle);
  }

  get dirtCount(): number {
    return native().getCounts(this.nativeHandle).dirtCount;
  }

  /** Searches on the JS thread: a query takes well under a millisecond on most indexes */
  search(
    query: Query<T>,
    searchOptions: SearchOptions<T> = {}
  ): SearchResult<T>[] {
    const [queryJson, optionsJson, filter, limit] = this.prepareSearch(
      query,
      searchOptions
    );
    const output = native().search(
      this.nativeHandle,
      queryJson,
      optionsJson
    ) as NativeSearchOutput<T>;
    return this.filterResults(output.results, filter, limit);
  }

  /** Searches on the native background thread */
  async searchAsync(
    query: Query<T>,
    searchOptions: SearchOptions<T> = {}
  ): Promise<SearchResult<T>[]> {
    const [queryJson, optionsJson, filter, limit] = this.prepareSearch(
      query,
      searchOptions
    );
    const output = (await native().searchAsync(
      this.nativeHandle,
      queryJson,
      optionsJson
    )) as NativeSearchOutput<T>;
    return this.filterResults(output.results, filter, limit);
  }

  /**
   * MiniSearch's autoSuggest: AND of the terms, prefix search on the last one by default. Every matching
   * document counts; a `limit` given to autoSuggest keeps that many suggestions.
   */
  autoSuggest(
    queryString: string,
    options: SearchOptions<T> = {}
  ): Suggestion[] {
    const merged: SearchOptions<T> = {
      ...DEFAULT_AUTO_SUGGEST_OPTIONS,
      ...this.options.autoSuggestOptions,
      ...options,
    };
    const suggestionLimit = merged.limit;
    const suggestions = new Map<
      string,
      { score: number; terms: string[]; count: number }
    >();
    for (const { score, terms } of this.search(queryString, {
      ...merged,
      limit: 0,
    })) {
      const phrase = terms.join(' ');
      const suggestion = suggestions.get(phrase);
      if (suggestion != null) {
        suggestion.score += score;
        suggestion.count += 1;
      } else {
        suggestions.set(phrase, { score, terms, count: 1 });
      }
    }
    const results: Suggestion[] = [];
    for (const [suggestion, { score, terms, count }] of suggestions) {
      results.push({ suggestion, terms, score: score / count });
    }
    results.sort(byScore);
    return suggestionLimit != null && suggestionLimit > 0
      ? results.slice(0, suggestionLimit)
      : results;
  }

  /** The index serialized as MiniSearch's toJSON does: MiniSearch.loadJSON reads it back */
  toJSON(): unknown {
    return JSON.parse(this.toJSONString());
  }

  /** JSON.stringify(miniSearch), without the round trip through a JavaScript object */
  toJSONString(): string {
    return native().toJSON(this.nativeHandle);
  }

  /** Writes the binary snapshot of the index, which loadSnapshot maps back in milliseconds */
  saveSnapshot(path: string): Promise<void> {
    return native().saveSnapshot(this.nativeHandle, path);
  }

  /** Loads an index serialized by MiniSearch (JavaScript or native) on the JS thread */
  static loadJSON<T = Record<string, unknown>>(
    json: string,
    options: Options<T>
  ): MiniSearch<T> {
    const index = new MiniSearch<T>(options);
    try {
      native().loadJSON(index.nativeHandle, json);
    } catch (error) {
      index.release();
      throw error;
    }
    return index;
  }

  /** Loads an index serialized by MiniSearch on the native background thread */
  static loadJSONAsync<T = Record<string, unknown>>(
    json: string,
    options: Options<T>
  ): Promise<MiniSearch<T>> {
    return MiniSearch.loadInto(options, (handle) =>
      native().loadJSONAsync(handle, json)
    );
  }

  /** Loads an index serialized by MiniSearch from a file, without the JSON reaching JavaScript */
  static loadJSONFile<T = Record<string, unknown>>(
    path: string,
    options: Options<T>
  ): Promise<MiniSearch<T>> {
    return MiniSearch.loadInto(options, (handle) =>
      native().loadJSONFile(handle, path)
    );
  }

  /** Maps a snapshot written by saveSnapshot. Rejects when it was built with other options. */
  static loadSnapshot<T = Record<string, unknown>>(
    path: string,
    options: Options<T>
  ): Promise<MiniSearch<T>> {
    return MiniSearch.loadInto(options, (handle) =>
      native().loadSnapshot(handle, path)
    );
  }

  private static async loadInto<T>(
    options: Options<T>,
    load: (handle: number) => Promise<void>
  ): Promise<MiniSearch<T>> {
    const index = new MiniSearch<T>(options);
    try {
      await load(index.nativeHandle);
    } catch (error) {
      index.release();
      throw error;
    }
    return index;
  }

  private prepareSearch(
    query: Query<T>,
    searchOptions: SearchOptions<T>
  ): [string, string, SearchOptions<T>['filter'], number | undefined] {
    // A key given in the call, even undefined, wins over the index options, as in MiniSearch's spread
    const filter =
      'filter' in searchOptions
        ? searchOptions.filter
        : this.options.searchOptions?.filter;
    const limit =
      'limit' in searchOptions
        ? searchOptions.limit
        : this.options.searchOptions?.limit;
    const nativeOptions = toNativeOptions(
      searchOptions as SearchOptions<never>
    );
    // A JavaScript filter needs every result: the limit applies after it
    if (filter != null) {
      nativeOptions.limit = 0;
    }
    return [
      encodeOptions(queryToJson(query as Query<never>)),
      encodeOptions(nativeOptions),
      filter,
      limit,
    ];
  }

  private filterResults(
    results: SearchResult<T>[],
    filter: SearchOptions<T>['filter'],
    limit: number | undefined
  ): SearchResult<T>[] {
    if (filter == null) {
      return results;
    }
    const filtered = results.filter(filter);
    return limit != null && limit > 0 ? filtered.slice(0, limit) : filtered;
  }
}
