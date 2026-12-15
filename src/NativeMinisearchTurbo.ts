import { TurboModuleRegistry, type TurboModule } from 'react-native';

/**
 * The C++ Turbo Module. Indexes are referred to by a numeric handle; options, documents and queries
 * cross as JSON text, results as JavaScript objects built natively.
 */
export interface Spec extends TurboModule {
  createIndex(optionsJson: string): number;
  releaseIndex(handle: number): void;

  addAll(handle: number, documentsJson: string): void;
  addAllAsync(handle: number, documentsJson: string): Promise<void>;
  addAllFromFile(
    handle: number,
    path: string,
    layout: string,
    extraFieldsJson: string
  ): Promise<number>;
  discard(handle: number, idJson: string): void;
  removeAll(handle: number): void;
  vacuum(handle: number): Promise<void>;

  has(handle: number, idJson: string): boolean;
  getStoredFields(handle: number, idJson: string): string | null;
  /** Answered at once, even right after sync writes */
  getCounts(handle: number): {
    documentCount: number;
    dirtCount: number;
  };
  /** Publishes pending sync writes first, as a search does */
  getTermCount(handle: number): number;

  search(handle: number, queryJson: string, optionsJson: string): Object;
  searchAsync(
    handle: number,
    queryJson: string,
    optionsJson: string
  ): Promise<Object>;

  toJSON(handle: number): string;
  loadJSON(handle: number, json: string): void;
  loadJSONAsync(handle: number, json: string): Promise<void>;
  loadJSONFile(handle: number, path: string): Promise<void>;
  saveSnapshot(handle: number, path: string): Promise<void>;
  loadSnapshot(handle: number, path: string): Promise<void>;
}

// Looked up without throwing: MiniSearch reports a missing module when an index is created
export default TurboModuleRegistry.get<Spec>('MinisearchTurbo');
