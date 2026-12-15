import NativeMinisearchTurbo from './NativeMinisearchTurbo';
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

const toIdJson = (id: unknown): string => {
  const json = JSON.stringify(id);
  if (json === undefined) {
    throw new TypeError(`MiniSearch: invalid document id ${String(id)}`);
  }
  return json;
};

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
  return where === undefined ? rest : { ...rest, filter: where };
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

  constructor(options: Options<T>) {
    if (options == null || options.fields == null) {
      throw new Error('MiniSearch: option "fields" must be provided');
    }
    rejectCallbacks(options, 'option');
    this.options = options;
    // autoSuggestOptions only matter to autoSuggest, in JavaScript
    const { searchOptions, ...rest } = options;
    delete rest.autoSuggestOptions;
    this.handle = NativeMinisearchTurbo.createIndex(
      JSON.stringify({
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
      NativeMinisearchTurbo.releaseIndex(this.handle);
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
    NativeMinisearchTurbo.addAll(this.nativeHandle, JSON.stringify(documents));
  }

  /** Adds documents on the native background thread */
  addAllAsync(documents: readonly T[]): Promise<void> {
    return NativeMinisearchTurbo.addAllAsync(
      this.nativeHandle,
      JSON.stringify(documents)
    );
  }

  /**
   * Reads and indexes the documents of a JSON file on the native background thread, without the
   * documents ever reaching JavaScript. Resolves with the number of documents added.
   */
  addAllFromFile(
    path: string,
    { layout = 'array', extraFields }: AddAllFromFileOptions = {}
  ): Promise<number> {
    return NativeMinisearchTurbo.addAllFromFile(
      this.nativeHandle,
      path,
      layout,
      extraFields ? JSON.stringify(extraFields) : ''
    );
  }

  /** Removes a document from the results. Its postings go at the next vacuum. */
  discard(id: unknown): void {
    NativeMinisearchTurbo.discard(this.nativeHandle, toIdJson(id));
  }

  discardAll(ids: readonly unknown[]): void {
    for (const id of ids) {
      this.discard(id);
    }
  }

  /** Removes all the documents */
  removeAll(): void {
    NativeMinisearchTurbo.removeAll(this.nativeHandle);
  }

  /** Drops the data of discarded documents, on the native background thread */
  vacuum(): Promise<void> {
    return NativeMinisearchTurbo.vacuum(this.nativeHandle);
  }

  has(id: unknown): boolean {
    return NativeMinisearchTurbo.has(this.nativeHandle, toIdJson(id));
  }

  getStoredFields(id: unknown): Record<string, unknown> | undefined {
    const json = NativeMinisearchTurbo.getStoredFields(
      this.nativeHandle,
      toIdJson(id)
    );
    return json == null ? undefined : JSON.parse(json);
  }

  get documentCount(): number {
    return NativeMinisearchTurbo.getCounts(this.nativeHandle).documentCount;
  }

  get termCount(): number {
    return NativeMinisearchTurbo.getCounts(this.nativeHandle).termCount;
  }

  get dirtCount(): number {
    return NativeMinisearchTurbo.getCounts(this.nativeHandle).dirtCount;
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
    const output = NativeMinisearchTurbo.search(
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
    const output = (await NativeMinisearchTurbo.searchAsync(
      this.nativeHandle,
      queryJson,
      optionsJson
    )) as NativeSearchOutput<T>;
    return this.filterResults(output.results, filter, limit);
  }

  /** MiniSearch's autoSuggest: AND of the terms, prefix search on the last one by default */
  autoSuggest(
    queryString: string,
    options: SearchOptions<T> = {}
  ): Suggestion[] {
    const merged: SearchOptions<T> = {
      ...DEFAULT_AUTO_SUGGEST_OPTIONS,
      ...this.options.autoSuggestOptions,
      ...options,
    };
    const suggestions = new Map<
      string,
      { score: number; terms: string[]; count: number }
    >();
    for (const { score, terms } of this.search(queryString, merged)) {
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
    return results.sort(byScore);
  }

  /** The index serialized as MiniSearch's toJSON does: MiniSearch.loadJSON reads it back */
  toJSON(): unknown {
    return JSON.parse(this.toJSONString());
  }

  /** JSON.stringify(miniSearch), without the round trip through a JavaScript object */
  toJSONString(): string {
    return NativeMinisearchTurbo.toJSON(this.nativeHandle);
  }

  /** Writes the binary snapshot of the index, which loadSnapshot maps back in milliseconds */
  saveSnapshot(path: string): Promise<void> {
    return NativeMinisearchTurbo.saveSnapshot(this.nativeHandle, path);
  }

  /** Loads an index serialized by MiniSearch (JavaScript or native) on the JS thread */
  static loadJSON<T = Record<string, unknown>>(
    json: string,
    options: Options<T>
  ): MiniSearch<T> {
    const index = new MiniSearch<T>(options);
    try {
      NativeMinisearchTurbo.loadJSON(index.nativeHandle, json);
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
      NativeMinisearchTurbo.loadJSONAsync(handle, json)
    );
  }

  /** Loads an index serialized by MiniSearch from a file, without the JSON reaching JavaScript */
  static loadJSONFile<T = Record<string, unknown>>(
    path: string,
    options: Options<T>
  ): Promise<MiniSearch<T>> {
    return MiniSearch.loadInto(options, (handle) =>
      NativeMinisearchTurbo.loadJSONFile(handle, path)
    );
  }

  /** Maps a snapshot written by saveSnapshot. Rejects when it was built with other options. */
  static loadSnapshot<T = Record<string, unknown>>(
    path: string,
    options: Options<T>
  ): Promise<MiniSearch<T>> {
    return MiniSearch.loadInto(options, (handle) =>
      NativeMinisearchTurbo.loadSnapshot(handle, path)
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
    const filter = searchOptions.filter ?? this.options.searchOptions?.filter;
    const limit = searchOptions.limit ?? this.options.searchOptions?.limit;
    const nativeOptions = toNativeOptions(
      searchOptions as SearchOptions<never>
    );
    // A JavaScript filter needs every result: the limit applies after it
    if (filter != null) {
      nativeOptions.limit = 0;
    }
    return [
      JSON.stringify(queryToJson(query as Query<never>)),
      JSON.stringify(nativeOptions),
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
