#!/usr/bin/env node
import { execFileSync, spawnSync } from 'node:child_process';
import fs from 'node:fs';
import os from 'node:os';
import path from 'node:path';
import { fileURLToPath } from 'node:url';

const __dirname = path.dirname(fileURLToPath(import.meta.url));
const ROOT_DIR = path.resolve(__dirname, '..');
const BUILD_DIR = path.join(ROOT_DIR, 'build-wasm');
const OUT_DIR = path.join(ROOT_DIR, 'docs-site', 'public', 'wasm');
const IS_WIN = process.platform === 'win32';

function findOnPath(cmd, pathValue = process.env.PATH || '') {
  const dirs = pathValue.split(path.delimiter).filter(Boolean);
  const exts = IS_WIN ? ['.exe', '.cmd', '.bat', ''] : [''];
  for (const dir of dirs) {
    for (const ext of exts) {
      const candidate = path.join(dir, `${cmd}${ext}`);
      if (fs.existsSync(candidate) && fs.statSync(candidate).isFile()) {
        return candidate;
      }
    }
  }
  return null;
}

function loadEmsdkEnv(baseEnv) {
  const candidates = [];
  if (baseEnv.EMSDK) {
    candidates.push(baseEnv.EMSDK);
  }
  candidates.push(path.join(os.homedir(), 'emsdk'));

  for (const emsdkDir of candidates) {
    if (IS_WIN) {
      const envBat = path.join(emsdkDir, 'emsdk_env.bat');
      if (fs.existsSync(envBat)) {
        const output = execFileSync(
          'cmd.exe',
          ['/d', '/c', `"call "${envBat}" >nul 2>&1 && set"`],
          { env: baseEnv, encoding: 'utf8', windowsVerbatimArguments: true }
        );
        const merged = { ...baseEnv };
        for (const line of output.split(/\r?\n/)) {
          const idx = line.indexOf('=');
          if (idx > 0) {
            merged[line.slice(0, idx)] = line.slice(idx + 1);
          }
        }
        return merged;
      }
    } else {
      const envSh = path.join(emsdkDir, 'emsdk_env.sh');
      if (fs.existsSync(envSh)) {
        const output = execFileSync(
          'bash',
          ['-c', `source "${envSh}" >/dev/null 2>&1 && env -0`],
          { env: baseEnv, encoding: 'utf8' }
        );
        const merged = { ...baseEnv };
        for (const entry of output.split('\0')) {
          const idx = entry.indexOf('=');
          if (idx > 0) {
            merged[entry.slice(0, idx)] = entry.slice(idx + 1);
          }
        }
        return merged;
      }
    }
  }

  return null;
}

function runCommand(cmdPath, args, env) {
  let result;
  if (IS_WIN && /\.(bat|cmd)$/i.test(cmdPath)) {
    result = spawnSync('cmd.exe', ['/d', '/c', cmdPath, ...args], {
      env,
      stdio: 'inherit',
    });
  } else {
    result = spawnSync(cmdPath, args, {
      env,
      stdio: 'inherit',
    });
  }
  if (result.error) {
    throw result.error;
  }
  if (result.status !== 0) {
    process.exit(result.status ?? 1);
  }
}

let env = { ...process.env };
let emcmakePath = findOnPath('emcmake', env.PATH);

if (!emcmakePath) {
  const emsdkEnv = loadEmsdkEnv(env);
  if (emsdkEnv) {
    env = emsdkEnv;
    emcmakePath = findOnPath('emcmake', env.PATH);
  }
}

if (!emcmakePath) {
  console.error(
    IS_WIN
      ? 'Error: emcmake not found. Run emsdk_env.bat or set EMSDK=C:\\path\\to\\emsdk.'
      : 'Error: emcmake not found. Source emsdk_env.sh or set EMSDK=/path/to/emsdk.'
  );
  process.exit(1);
}

const cmakePath = findOnPath('cmake', env.PATH);
if (!cmakePath) {
  console.error('Error: cmake not found on PATH.');
  process.exit(1);
}

const configureArgs = [
  cmakePath,
  '-S',
  ROOT_DIR,
  '-B',
  BUILD_DIR,
];

const cacheFile = path.join(BUILD_DIR, 'CMakeCache.txt');
if (IS_WIN) {
  if (fs.existsSync(cacheFile)) {
    const cache = fs.readFileSync(cacheFile, 'utf8');
    const match = cache.match(/^CMAKE_GENERATOR:INTERNAL=(.+)$/m);
    if (match) {
      configureArgs.push('-G', match[1].trim());
    }
  } else if (findOnPath('ninja', env.PATH)) {
    configureArgs.push('-G', 'Ninja');
  } else if (findOnPath('mingw32-make', env.PATH)) {
    configureArgs.push('-G', 'MinGW Makefiles');
  }
}

configureArgs.push(
  '-DCMAKE_BUILD_TYPE=Release',
  '-DBUILD_TESTING=OFF',
  '-DXSEL_BUILD_WASM=ON',
  '-DXSEL_ENABLE_DEBUG_TRACE=ON'
);

runCommand(emcmakePath, configureArgs, env);

const parallel = env.CMAKE_BUILD_PARALLEL_LEVEL || '2';
runCommand(
  cmakePath,
  ['--build', BUILD_DIR, '--target', 'xsel2_wasm', '--parallel', parallel],
  env
);

fs.mkdirSync(OUT_DIR, { recursive: true });
for (const file of ['xsel2.js', 'xsel2.wasm']) {
  const candidates = [
    path.join(BUILD_DIR, 'src', file),
    path.join(BUILD_DIR, file),
  ];
  const srcFile = candidates.find((candidate) => fs.existsSync(candidate));
  if (!srcFile) {
    throw new Error(`Built WASM artifact not found: ${candidates.join(' or ')}`);
  }
  fs.copyFileSync(srcFile, path.join(OUT_DIR, file));
}

console.log('WASM build complete:');
for (const file of ['xsel2.js', 'xsel2.wasm']) {
  const target = path.join(OUT_DIR, file);
  const sizeKb = (fs.statSync(target).size / 1024).toFixed(1);
  console.log(`  ${target} (${sizeKb} KB)`);
}
