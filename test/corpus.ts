/** Deterministic test documents */
/* eslint-disable no-bitwise */

const mulberry32 = (seed: number) => () => {
  let t = (seed += 0x6d2b79f5);
  t = Math.imul(t ^ (t >>> 15), t | 1);
  t ^= t + Math.imul(t ^ (t >>> 7), t | 61);
  return ((t ^ (t >>> 14)) >>> 0) / 4294967296;
};

const SYLLABLES = [
  'ba',
  'ce',
  'di',
  'fo',
  'gu',
  'la',
  'me',
  'ni',
  'po',
  'ru',
  'sa',
  'te',
  'vi',
  'zo',
  'qua',
  'ste',
  'ri',
  'an',
  'el',
  'or',
  'ü',
  'é',
  'ñ',
  'ça',
  'œu',
  'ß',
];

export type Doc = {
  id: number | string;
  title?: string | null;
  text?: string;
  tags?: (string | number | null)[];
  year?: number;
  category?: string;
};

export const syntheticDocuments = (count: number, seed = 42): Doc[] => {
  const random = mulberry32(seed);
  const pick = <V>(list: readonly V[]): V =>
    list[Math.floor(random() * list.length)] as V;
  const word = () => {
    let text = '';
    const syllables = 1 + Math.floor(random() * 3);
    for (let i = 0; i < syllables; i++) text += pick(SYLLABLES);
    return random() < 0.15 ? text[0]!.toUpperCase() + text.slice(1) : text;
  };
  const sentence = (words: number) =>
    Array.from({ length: words }, word).join(
      pick([' ', ' ', ', ', '-', '. ', ' ('])
    );
  return Array.from({ length: count }, (_, index) => {
    const document: Doc = {
      id: index % 7 === 0 ? `doc-${index}` : index,
      title: sentence(1 + Math.floor(random() * 4)),
      text: sentence(3 + Math.floor(random() * 20)),
      category: pick(['a', 'b', 'c']),
      year: 1990 + Math.floor(random() * 30),
    };
    if (random() < 0.5)
      document.tags = [word(), word(), random() < 0.2 ? null : 42];
    if (random() < 0.05) delete document.text;
    if (random() < 0.03) document.title = null;
    return document;
  });
};

export const PLANTS = [
  {
    name: 'Quercus robur L.',
    commonNames: ['Chêne pédonculé'],
    kind: 'species',
  },
  {
    name: 'Quercus ilex L.',
    commonNames: ['Chêne vert', 'Yeuse'],
    kind: 'species',
  },
  {
    name: 'Quercus pubescens Willd.',
    commonNames: ['Chêne pubescent'],
    kind: 'species',
  },
  {
    name: 'Fagus sylvatica L.',
    commonNames: ['Hêtre commun'],
    kind: 'species',
  },
  {
    name: 'Taraxacum officinale F.H.Wigg.',
    commonNames: ['Pissenlit'],
    kind: 'species',
  },
  { name: 'Bellis perennis L.', commonNames: ['Pâquerette'], kind: 'species' },
  {
    name: 'Lavandula angustifolia Mill.',
    commonNames: ['Lavande vraie'],
    kind: 'species',
  },
  {
    name: 'Rosmarinus officinalis L.',
    commonNames: ['Romarin'],
    kind: 'species',
  },
  { name: 'Papaver rhoeas L.', commonNames: ['Coquelicot'], kind: 'species' },
  {
    name: '× Chitalpa tashkentensis Elias & Wisura',
    commonNames: [],
    kind: 'species',
  },
  { name: 'Quercus', kind: 'genus' },
  { name: 'Fagus', kind: 'genus' },
  { name: 'Fagaceae', kind: 'family' },
  { name: 'Lamiaceae', kind: 'family' },
];

export const TRICKY_DOCUMENTS = [
  { id: 1, title: 'İstanbul ΟΔΟΣ Straße', text: 'ǅemal Ǆ ǉ ΣΑΣ σας' },
  { id: '1', title: '東京 タワー', text: 'привет МИР' },
  { id: 2, title: '  leading and trailing  ', text: '...' },
  { id: 3, title: '😀 emoji 😀', text: 'a b c—d' },
  { id: 4, title: 'cœur Ærø ﬁne', text: 'naïve café FAÇADE' },
];

/** The foldDiacritics processor, in JavaScript */
const EXTRA_FOLDS: Record<string, string> = {
  æ: 'ae',
  œ: 'oe',
  ø: 'o',
  ß: 'ss',
  ł: 'l',
  đ: 'd',
  ð: 'd',
  þ: 'th',
  ı: 'i',
  ς: 'σ',
};
export const foldDiacritics = (term: string): string =>
  [...term]
    .map((char) => {
      const lower = char.toLowerCase();
      const stripped = lower.normalize('NFD').replace(/[̀-ͯ]/g, '');
      const base = stripped.normalize('NFC') === lower ? lower : stripped;
      return [...base].map((c) => EXTRA_FOLDS[c] ?? c).join('');
    })
    .join('');
