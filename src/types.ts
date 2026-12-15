/** Native term processors; JavaScript callbacks cannot run on the native threads */
export type TermProcessorName = 'lowercase' | 'foldDiacritics' | 'none';

export type CombinationOperator =
  'OR' | 'AND' | 'AND_NOT' | 'or' | 'and' | 'and_not';

export type BM25Params = {
  /** Term frequency saturation point. Defaults to 1.2 */
  k: number;
  /** Length normalization impact. Defaults to 0.7 */
  b: number;
  /** BM25+ frequency normalization lower bound. Defaults to 0.5 */
  d: number;
};

/**
 * A native filter clause: a document passes when one of the values of `field` (a stored field, or the
 * id field) is in `in` or starts with one of `prefix`. Clauses of an array must all pass.
 */
export type WhereClause = {
  field: string;
  in?: readonly string[];
  prefix?: readonly string[];
};

export type SearchOptions<T = unknown> = {
  /** Fields to search in, all of them by default */
  fields?: readonly string[];
  /** Field boosts, e.g. { title: 2 } */
  boost?: Readonly<Record<string, number>>;
  /** Prefix search on every term, or on the last one only ('last', as autoSuggest does) */
  prefix?: boolean | 'last';
  /** Fuzzy search: true (0.2), a share of the term length below 1, or an edit distance */
  fuzzy?: boolean | number;
  /** Fuzzy search only applies to terms at least this long */
  fuzzyMinLength?: number;
  /** Maximum edit distance of a fractional fuzzy. Defaults to 6 */
  maxFuzzy?: number;
  /** Weights of prefix and fuzzy matches, relative to exact ones */
  weights?: { fuzzy?: number; prefix?: number };
  combineWith?: CombinationOperator;
  bm25?: BM25Params;
  /** Native filter, applied before `limit` without leaving the native side */
  where?: WhereClause | readonly WhereClause[];
  /** Keep the best `limit` results only */
  limit?: number;
  /** JavaScript filter, applied after the native search (and `where`): prefer `where` for speed */
  filter?: (result: SearchResult<T>) => boolean;
};

export type Options<T = unknown> = {
  /** Fields to index */
  fields: readonly string[];
  /** Field holding the unique id of a document. Defaults to 'id' */
  idField?: string;
  /** Fields returned with the search results */
  storeFields?: readonly string[];
  /** Native term processor. Defaults to 'lowercase', as MiniSearch */
  processTerm?: TermProcessorName;
  /** Default search options */
  searchOptions?: SearchOptions<T>;
  /** Default options of autoSuggest */
  autoSuggestOptions?: SearchOptions<T>;
};

export type MatchInfo = Record<string, string[]>;

export type SearchResult<T = unknown> = {
  id: unknown;
  score: number;
  /** Matched terms of the documents */
  terms: string[];
  /** Query terms that matched */
  queryTerms: string[];
  /** For each matched term, the fields it matched in */
  match: MatchInfo;
} & Partial<T> &
  Record<string, unknown>;

export type Suggestion = {
  suggestion: string;
  terms: string[];
  score: number;
};

/** `where` and `limit` apply to the whole search only */
export type QueryCombination<T = unknown> = Omit<
  SearchOptions<T>,
  'where' | 'limit'
> & {
  queries: Query<T>[];
};

export type Query<T = unknown> = QueryCombination<T> | string | symbol;

/** How the documents of a JSON file are laid out */
export type DocumentLayout =
  /** [{ "id": ..., ... }, ...] */
  | 'array'
  /** { "<id>": { ... }, ... }: each key is the id of the document it maps to */
  | 'keyed';

export type AddAllFromFileOptions = {
  layout?: DocumentLayout;
  /** Fields added to every document, e.g. { kind: 'species' } */
  extraFields?: Readonly<Record<string, unknown>>;
};
