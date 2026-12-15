import { execFileSync } from 'node:child_process';
import {
  existsSync,
  mkdirSync,
  mkdtempSync,
  readdirSync,
  statSync,
  writeFileSync,
} from 'node:fs';
import { tmpdir } from 'node:os';
import { join } from 'node:path';

const ROOT = join(__dirname, '..', '..');
const CORE = join(ROOT, 'cpp', 'core');
export const CLI_PATH = join(ROOT, 'build', 'cli');

export type StepOutput = {
  ok: boolean;
  ms?: number;
  value?: unknown;
  error?: string;
};

/** Compiles the host test driver when a source is newer than it */
export const buildCli = (): void => {
  const sources = [
    ...readdirSync(CORE)
      .filter((name) => name.endsWith('.cpp') || name.endsWith('.h'))
      .map((name) => join(CORE, name)),
    join(__dirname, 'cli.cpp'),
  ];
  const builtAt = existsSync(CLI_PATH) ? statSync(CLI_PATH).mtimeMs : 0;
  if (sources.every((source) => statSync(source).mtimeMs < builtAt)) {
    return;
  }
  mkdirSync(join(ROOT, 'build'), { recursive: true });
  const compiler = process.env.CXX ?? 'c++';
  execFileSync(
    compiler,
    [
      '-std=c++20',
      '-O2',
      '-Wall',
      '-Wextra',
      `-I${CORE}`,
      ...sources.filter((source) => source.endsWith('.cpp')),
      '-o',
      CLI_PATH,
    ],
    { stdio: 'inherit' }
  );
};

export const tempDir = (): string =>
  mkdtempSync(join(tmpdir(), 'minisearch-turbo-'));

/** Runs a scenario through the C++ engine; one output per step */
export const runNative = (options: object, steps: object[]): StepOutput[] => {
  const scenarioPath = join(tempDir(), 'scenario.json');
  writeFileSync(scenarioPath, JSON.stringify({ options, steps }));
  const output = execFileSync(CLI_PATH, [scenarioPath], {
    encoding: 'utf8',
    maxBuffer: 1024 * 1024 * 1024,
  });
  return output
    .trim()
    .split('\n')
    .map((line) => JSON.parse(line) as StepOutput);
};
