import { chromium, webkit } from '@playwright/test';
import { spawn } from 'node:child_process';
import { mkdir, writeFile, readdir, stat, readFile, copyFile } from 'node:fs/promises';
import { PNG } from 'pngjs';
import path from 'node:path';

const root = path.resolve(import.meta.dirname, '../..');
const deployment = path.resolve(process.argv[2] || path.join(root, 'build-web/web'));
const artifacts = path.resolve(process.argv[3] || path.join(root, 'test-artifacts/web-runtime'));
await mkdir(artifacts, { recursive: true });

const server = spawn('python3', [path.join(root, 'tools/web/serve.py'), deployment, '--port', '0'], {
  stdio: ['ignore', 'pipe', 'pipe'],
});
const serverAddress = await new Promise((resolve, reject) => {
  let output = '';
  server.stdout.on('data', chunk => {
    output += chunk.toString();
    const match = output.match(/http:\/\/127\.0\.0\.1:(\d+)\//);
    if (match) resolve(`http://127.0.0.1:${match[1]}/`);
  });
  server.stderr.on('data', chunk => { output += chunk.toString(); });
  server.once('error', reject);
  server.once('exit', code => reject(new Error(`Static server exited (${code}): ${output}`)));
  setTimeout(() => reject(new Error(`Static server timeout: ${output}`)), 10000).unref();
});

const logs = [];
const failedRequests = [];
async function directorySize(directory) {
  let total = 0;
  for (const entry of await readdir(directory, { withFileTypes: true })) {
    const target = path.join(directory, entry.name);
    total += entry.isDirectory() ? await directorySize(target) : (await stat(target)).size;
  }
  return total;
}
const metrics = { deployment_bytes: await directorySize(deployment) };
const hdr = process.env.FURY_HDR;
if (hdr === '0' || hdr === '1') metrics.hdr = Number(hdr);
const captureName = hdr === '0' ? 'hdr-0.png' : 'hdr-1.png';
const expectDeviceLoss = process.env.FURY_DEVICE_LOSS_TEST === '1';
const expectedFatal = process.env.FURY_EXPECT_FATAL || '';
let browser;
let failures = 0;
try {
  const browserName = process.env.FURY_BROWSER || 'chromium';
  browser = browserName === 'webkit'
    ? await webkit.launch({ headless: true })
    : await chromium.launch({
    headless: true,
    args: [
      '--enable-unsafe-webgpu',
      '--enable-features=Vulkan',
      '--use-webgpu-adapter=swiftshader',
      '--use-angle=swiftshader',
      '--enable-unsafe-swiftshader',
    ],
  });
  const page = await browser.newPage({ viewport: { width: 1280, height: 720 } });
  page.on('console', message => {
    const line = `${message.type()}: ${message.text()}`;
    logs.push(line);
    if (!expectDeviceLoss && !expectedFatal && /\[Fury fatal\]|WebGPU validation|Dawn error|Uncaught/i.test(line)) ++failures;
  });
  page.on('pageerror', error => {
    logs.push(`pageerror: ${error.stack || error}`);
    ++failures;
  });
  page.on('requestfailed', request => failedRequests.push(`${request.url()}: ${request.failure()?.errorText}`));
  page.on('request', request => {
    const url = request.url();
    if (/\.(glsl|hlsl|slang|spv|metal)([?#]|$)|\/(slang|tint)\//i.test(url)) {
      logs.push(`unexpected compiler/source request: ${url}`);
      ++failures;
    }
  });
  const coldStarted = Date.now();
  const query = new URLSearchParams({ deterministic: '1' });
  if (hdr === '0' || hdr === '1') query.set('hdr', hdr);
  const response = await page.goto(`${serverAddress}fury.html?${query}`, { waitUntil: 'domcontentloaded' });
  if (!response || !response.ok()) throw new Error(`Deployment returned ${response?.status()}`);
  const headers = response.headers();
  if (headers['cross-origin-opener-policy'] || headers['cross-origin-embedder-policy']) {
    throw new Error('The baseline server must not require COOP/COEP');
  }
  if (expectedFatal) {
    await page.waitForFunction(() => window.Fury?.failed === true, undefined, { timeout: 30000 });
    const failureText = await page.locator('#fatal-message').textContent();
    if (!failureText.includes(expectedFatal)) throw new Error(`Expected fatal containing '${expectedFatal}', got '${failureText}'`);
    const bootSplash = await page.locator('#boot-splash').evaluate(el => getComputedStyle(el).display);
    if (bootSplash !== 'none') throw new Error('Boot splash hid fatal diagnostics');
    logs.push(`expected failure path: PASS (${failureText})`);
  } else {
  const initialBoot = await page.evaluate(() => {
    const splash = document.getElementById('boot-splash');
    return {
      running: window.Fury?.markers?.running === true,
      display: splash ? getComputedStyle(splash).display : 'missing',
      background: getComputedStyle(splash || document.body).backgroundColor,
      favicon: document.querySelector('link[rel~="icon"]')?.href || '',
    };
  });
  if (!initialBoot.running) {
    if (initialBoot.display !== 'flex' || initialBoot.background !== 'rgb(0, 0, 0)' || !initialBoot.favicon.startsWith('data:image/svg+xml')) {
      throw new Error(`Invalid startup splash state: ${JSON.stringify(initialBoot)}`);
    }
    await page.screenshot({ path: path.join(artifacts, 'boot-splash.png') });
    logs.push('startup black splash + favicon: PASS');
  }
  await page.waitForFunction(() => window.Fury?.markers?.running === true, undefined, { timeout: 120000 });
  await page.waitForFunction(() => window.Fury?.markers?.splash_dismissed === true, undefined, { timeout: 30000 });
  if (await page.locator('#boot-splash').evaluate(el => getComputedStyle(el).display) !== 'none') {
    throw new Error('Boot splash still visible after first game frame');
  }
  logs.push('boot splash dismissed after first game frame: PASS');
  metrics.cold_start_ms = Date.now() - coldStarted;
  const frameTiming = await page.evaluate(async () => {
    const deltas = [];
    let previous = performance.now();
    for (let i = 0; i < 60; ++i) {
      const now = await new Promise(resolve => requestAnimationFrame(resolve));
      deltas.push(now - previous);
      previous = now;
    }
    return { mean_ms: deltas.reduce((a, b) => a + b, 0) / deltas.length, max_ms: Math.max(...deltas), heap_bytes: Module.HEAPU8.byteLength };
  });
  Object.assign(metrics, frameTiming);
  await page.waitForFunction(() => window.Fury.markers.deterministic_ready === true, undefined, { timeout: 60000 });
  const capture = await page.evaluate(async () => {
    const result = await window.Fury.capture();
    const source = new Uint8ClampedArray(result.bytes);
    const output = document.createElement('canvas');
    output.width = result.width;
    output.height = result.height;
    const context = output.getContext('2d');
    const image = context.createImageData(result.width, result.height);
    const rowBytes = result.width * 4;
    for (let y = 0; y < result.height; ++y) {
      image.data.set(source.subarray((result.height - 1 - y) * rowBytes, (result.height - y) * rowBytes), y * rowBytes);
    }
    context.putImageData(image, 0, 0);
    let nonzero = 0;
    for (let i = 0; i < source.length; i += 4) {
      if (source[i] || source[i + 1] || source[i + 2]) ++nonzero;
    }
    return { png: output.toDataURL('image/png').split(',')[1], nonzero, width: result.width, height: result.height };
  });
  if (capture.nonzero === 0) throw new Error('Async backbuffer capture is blank');
  const actualPng = Buffer.from(capture.png, 'base64');
  await writeFile(path.join(artifacts, captureName), actualPng);
  const baselinePath = path.join(root, 'tests/baselines', browserName === 'webkit' ? 'webgpu-browser' : 'webgpu-chromium', captureName);
  if (!process.env.FURY_SKIP_IMAGE) try {
    const expectedPng = await readFile(baselinePath);
    await copyFile(baselinePath, path.join(artifacts, `expected-${captureName}`));
    const actual = PNG.sync.read(actualPng);
    const expected = PNG.sync.read(expectedPng);
    if (actual.width !== expected.width || actual.height !== expected.height) throw new Error('Baseline dimensions differ');
    const diff = new PNG({ width: actual.width, height: actual.height });
    let sum = 0;
    let over8 = 0;
    for (let i = 0; i < actual.data.length; ++i) {
      const delta = Math.abs(actual.data[i] - expected.data[i]);
      sum += delta;
      if (delta > 8) over8++;
      diff.data[i] = Math.min(255, delta * 4);
    }
    const pixels = actual.data.length / 4;
    const comparison = { mean_abs_diff: sum / actual.data.length, frac_gt_8: over8 / pixels };
    await writeFile(path.join(artifacts, `diff-${captureName}`), PNG.sync.write(diff));
    await writeFile(path.join(artifacts, 'comparison.json'), JSON.stringify(comparison, null, 2));
    logs.push(`image comparison: ${JSON.stringify(comparison)}`);
    if (comparison.mean_abs_diff > 1.0 || comparison.frac_gt_8 > 0.005) {
      throw new Error(`Browser baseline mismatch: ${JSON.stringify(comparison)}`);
    }
  } catch (error) {
    if (error.code === 'ENOENT') throw new Error(`Missing browser baseline ${baselinePath}; review and add it explicitly`);
    throw error;
  }
  await writeFile(path.join(artifacts, 'capture.json'), JSON.stringify({ nonzero: capture.nonzero, width: capture.width, height: capture.height }, null, 2));
  const bufferBytes = await page.evaluate(async () => Array.from(await window.Fury.bufferCapture()));
  if (JSON.stringify(bufferBytes) !== JSON.stringify([0x78, 0x56, 0x34, 0x12])) {
    throw new Error(`Buffer readback mismatch: ${bufferBytes}`);
  }
  logs.push('buffer readback across frames: PASS');
  if (!process.env.FURY_SKIP_SEMANTICS) {
  const semantics = await page.evaluate(() => ({
    physics: window.Fury.physicsSelfTest(),
    loader: window.Fury.loaderSelfTest(),
  }));
  if (semantics.physics !== 1 || semantics.loader !== 1) {
    throw new Error(`Semantic self-test failed: ${JSON.stringify(semantics)}`);
  }
  logs.push('single-threaded Jolt and inline loader semantics: PASS');
  }
  if (await page.evaluate(() => window.Fury.uiSetup()) !== 1) throw new Error('RmlUi setup failed');
  await page.mouse.click(20, 20);
  await page.evaluate(() => new Promise(resolve => requestAnimationFrame(() => requestAnimationFrame(resolve))));
  if (await page.evaluate(() => window.Fury.uiSelfTest()) !== 1) throw new Error('Physical RmlUi click failed');
  await page.evaluate(() => {
    document.getElementById('canvas').addEventListener('mousedown', () => {
      Module._fury_web_grab_mouse();
    }, { once: true });
  });
  await page.mouse.click(480, 270);
  const grabbed = await page.evaluate(() => window.Fury.inputState());
  if ((grabbed & 16) === 0) throw new Error('Pointer lock was not acquired from a user gesture');
  await page.keyboard.down('w');
  await page.evaluate(() => window.dispatchEvent(new Event('blur')));
  await page.evaluate(() => new Promise(resolve => requestAnimationFrame(() => requestAnimationFrame(resolve))));
  await page.keyboard.up('w');
  const transient = await page.evaluate(() => window.Fury.inputState());
  if ((transient & 14) !== 0) throw new Error(`Focus reset left transient input active: ${transient}`);
  logs.push('RmlUi click, pointer-lock gesture, and focus reset: PASS');
  const markers = await page.evaluate(() => window.Fury.markers);
  logs.push(`markers: ${JSON.stringify(markers)}`);
  if (markers.single_threaded_services !== 1) throw new Error('Worker-free service marker is false');
  if (markers.texture_compression_bc !== 0) throw new Error('Baseline package requested BC compression');
  await page.evaluate(() => window.Fury.captureRequest());
  const warmStarted = Date.now();
  await page.reload({ waitUntil: 'domcontentloaded' });
  await page.waitForFunction(() => window.Fury?.markers?.running === true, undefined, { timeout: 120000 });
  metrics.warm_start_ms = Date.now() - warmStarted;
  await writeFile(path.join(artifacts, 'metrics.json'), JSON.stringify(metrics, null, 2));
  await page.setViewportSize({ width: 960, height: 540 });
  await page.waitForFunction(() => document.getElementById('canvas').width === 960 && document.getElementById('canvas').height === 540);
  await page.evaluate(() => window.dispatchEvent(new Event('focus')));
  await page.evaluate(() => document.exitPointerLock?.());
  await page.evaluate(() => new Promise(resolve => requestAnimationFrame(() => requestAnimationFrame(resolve))));
  if (expectDeviceLoss) {
    await page.evaluate(() => {
      window.Fury.captureRequest();
      window.Fury.deviceLoss();
    });
    await page.waitForFunction(() => window.Fury?.failed === true, undefined, { timeout: 10000 });
    const failureText = await page.locator('#fatal-message').textContent();
    if (!failureText) throw new Error('Device loss produced no overlay');
    logs.push(`device loss with pending capture: PASS (${failureText})`);
  } else {
    await page.mouse.click(480, 270);
    await page.keyboard.down('Escape');
    await page.evaluate(() => new Promise(resolve => requestAnimationFrame(() => requestAnimationFrame(resolve))));
    await page.keyboard.up('Escape');
    await page.waitForFunction(() => window.Fury?.markers?.closed === true, undefined, { timeout: 10000 });
    logs.push('resize, keyboard input, and clean close: PASS');
  }
  logs.push('reload with pending capture: PASS');
  }
  if (failedRequests.length) throw new Error(`Failed requests: ${failedRequests.join('; ')}`);
  if (failures) throw new Error(`${failures} fatal browser diagnostics`);
} catch (error) {
  logs.push(`FAIL: ${error.stack || error}`);
  failures = Math.max(1, failures);
} finally {
  await writeFile(path.join(artifacts, 'browser.log'), `${logs.join('\n')}\n`);
  if (browser) await browser.close();
  server.kill('SIGTERM');
}

if (failures) {
  console.error(logs.join('\n'));
  process.exitCode = 1;
} else {
  console.log(`Web runtime smoke passed; artifacts: ${artifacts}`);
}
