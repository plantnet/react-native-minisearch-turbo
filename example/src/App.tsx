import { useEffect, useMemo, useRef, useState } from 'react';
import {
  ActivityIndicator,
  FlatList,
  SafeAreaView,
  StyleSheet,
  Text,
  TextInput,
  View,
} from 'react-native';
import MiniSearch, { type SearchResult } from 'react-native-minisearch-turbo';

type Plant = { id: number; name: string; commonNames: string[] };

const GENERA = [
  'Quercus',
  'Fagus',
  'Acer',
  'Rosa',
  'Salix',
  'Pinus',
  'Abies',
  'Prunus',
  'Ilex',
  'Betula',
];
const EPITHETS = [
  'alba',
  'robur',
  'rubra',
  'sylvatica',
  'officinalis',
  'vulgaris',
  'montana',
  'arvensis',
  'minor',
  'major',
];
const COMMON = [
  'chêne',
  'hêtre',
  'érable',
  'rosier',
  'saule',
  'pin',
  'sapin',
  'cerisier',
  'houx',
  'bouleau',
];
const DOCUMENT_COUNT = 100_000;

/** Deterministic plant-like documents */
const makeDocuments = (): Plant[] =>
  Array.from({ length: DOCUMENT_COUNT }, (_, id) => {
    const genus = id % GENERA.length;
    const epithet = Math.floor(id / GENERA.length) % EPITHETS.length;
    const variant = Math.floor(id / (GENERA.length * EPITHETS.length));
    return {
      id,
      name: `${GENERA[genus]} ${EPITHETS[epithet]} var${variant}`,
      commonNames: [`${COMMON[genus]} ${EPITHETS[epithet]} ${variant}`],
    };
  });

export default function App() {
  const indexRef = useRef<MiniSearch<Plant> | null>(null);
  const [buildMs, setBuildMs] = useState<number | null>(null);
  const [query, setQuery] = useState('chene rubra');
  const [error, setError] = useState<string | null>(null);

  useEffect(() => {
    const index = new MiniSearch<Plant>({
      fields: ['name', 'commonNames'],
      storeFields: ['name', 'commonNames'],
      processTerm: 'foldDiacritics',
      searchOptions: {
        prefix: true,
        fuzzy: 0.2,
        boost: { name: 2 },
        limit: 20,
      },
    });
    indexRef.current = index;
    const started = performance.now();
    index
      .addAllAsync(makeDocuments())
      .then(() => setBuildMs(performance.now() - started))
      .catch((reason: unknown) => setError(String(reason)));
    return () => index.release();
  }, []);

  const [results, searchMs] = useMemo((): [SearchResult<Plant>[], number] => {
    const index = indexRef.current;
    if (buildMs === null || index === null || !query.trim()) {
      return [[], 0];
    }
    const started = performance.now();
    const found = index.search(query, { combineWith: 'AND' });
    return [found, performance.now() - started];
  }, [buildMs, query]);

  return (
    <SafeAreaView style={styles.container}>
      <Text style={styles.title}>react-native-minisearch-turbo</Text>
      {buildMs === null ? (
        <View style={styles.row}>
          <ActivityIndicator />
          <Text>Indexing {DOCUMENT_COUNT.toLocaleString()} documents…</Text>
        </View>
      ) : (
        <Text testID="build-time">
          Indexed {DOCUMENT_COUNT.toLocaleString()} documents in{' '}
          {buildMs.toFixed(0)} ms
        </Text>
      )}
      {error && <Text style={styles.error}>{error}</Text>}
      <TextInput
        testID="search-input"
        style={styles.input}
        value={query}
        onChangeText={setQuery}
        autoCorrect={false}
        autoCapitalize="none"
        placeholder="Search"
      />
      {buildMs !== null && (
        <Text testID="search-time">
          {results.length} results in {searchMs.toFixed(2)} ms
        </Text>
      )}
      <FlatList
        data={results}
        keyExtractor={(item) => String(item.id)}
        renderItem={({ item }) => (
          <View style={styles.result}>
            <Text style={styles.name}>{item.name}</Text>
            <Text>{item.commonNames?.join(', ')}</Text>
            <Text style={styles.score}>
              {item.score.toFixed(2)} · {item.terms.join(' ')}
            </Text>
          </View>
        )}
      />
    </SafeAreaView>
  );
}

const styles = StyleSheet.create({
  container: { flex: 1, padding: 16, gap: 8 },
  title: { fontSize: 18, fontWeight: '600' },
  row: { flexDirection: 'row', gap: 8, alignItems: 'center' },
  input: { borderWidth: 1, borderColor: '#999', borderRadius: 8, padding: 8 },
  error: { color: 'red' },
  result: { paddingVertical: 6, borderBottomWidth: StyleSheet.hairlineWidth },
  name: { fontStyle: 'italic' },
  score: { color: '#666', fontSize: 12 },
});
