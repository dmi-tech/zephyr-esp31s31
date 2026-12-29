import assert from 'node:assert/strict';
import { after, test } from 'node:test';
import { build } from 'esbuild';

// Bundle the real TypeScript modules; no mock implementation or network access.
const originalFetch = globalThis.fetch;
const originalWindow = globalThis.window;
globalThis.window = { location: { protocol: 'https:', host: 'fixture.invalid' } };
const bundle = await build({
  stdin: { contents: `export * from './src/service/wifiApi';
    export * from './src/service/deviceConfigApi';
    export * from './src/service/dashboardTopologyApi';`,
    resolveDir: new URL('..', import.meta.url).pathname, loader: 'ts' },
  bundle: true, format: 'esm', platform: 'node', write: false,
});
const api = await import(`data:text/javascript;base64,${Buffer.from(bundle.outputFiles[0].text).toString('base64')}`);
after(() => { globalThis.fetch = originalFetch; globalThis.window = originalWindow; });

const capabilities = { read_only: true, wifi_configuration: 'protected-setup', firmware_update: 'otafleet-console' };
const status = () => new Response(JSON.stringify({ status: 'ok', capabilities }), {
  status: 200, headers: { 'content-type': 'application/json' },
});

test('protected setup rejects a Wi-Fi password before any mutation request', async () => {
  const calls = [];
  globalThis.fetch = async (path, options) => { calls.push({ path, options }); return status(); };
  await assert.rejects(api.connectToWiFi({ ssid: 'fixture', password: 'test-only-password' }));
  assert.equal(calls.length, 1);
  assert.equal(calls[0].path, '/api/status');
  assert.notEqual(calls[0].options?.method, 'POST');
  assert.equal(JSON.stringify(calls).includes('test-only-password'), false);
});

test('unavailable capability API fails closed before submitting credentials', async () => {
  const calls = [];
  globalThis.fetch = async (path, options) => { calls.push({ path, options }); return new Response('', { status: 503 }); };
  await assert.rejects(api.connectToWiFi({ ssid: 'fixture', password: 'test-only-password' }));
  assert.deepEqual(calls.map(call => call.path), ['/api/status']);
});

test('read-only capability blocks device and topology configuration writes', async () => {
  for (const update of [api.updateDeviceConfig, api.updateTopologyConfig]) {
    const calls = [];
    globalThis.fetch = async (path, options) => { calls.push({ path, options }); return status(); };
    await assert.rejects(update({}));
    assert.deepEqual(calls.map(call => call.path), ['/api/status']);
  }
});

test('legacy firmware without explicit capabilities never receives a Wi-Fi credential', async () => {
  const calls = [];
  const params = { ssid: 'fixture', password: 'test-only-password' };
  globalThis.fetch = async (path, options) => {
    calls.push({ path, options });
    return new Response(JSON.stringify({ status: 'ok' }), { status: 200 });
  };
  await assert.rejects(api.connectToWiFi(params), /capabilities/);
  assert.deepEqual(calls.map(call => call.path), ['/api/status']);
  assert.equal(JSON.stringify(calls).includes('test-only-password'), false);
});

test('missing runtime metrics remain unavailable rather than bundled sensor readings', () => {
  const config = { gateway: { status: false }, left_channels: [], transports: [],
    serial_debug: { status: false }, cloud: { status: false }, monitor: { status: false } };
  const result = api.mergeTopologyData(config, api.FALLBACK_DEVICE_CONFIG,
    { cpu: { status: 'unavailable' }, ram: { status: 'unavailable' } });
  assert.equal(result.temperature_humidity.temperature_c == null, true);
  assert.equal(result.temperature_humidity.humidity_percent == null, true);
  assert.equal(result.bus_traffic.can_msg_per_second == null, true);
  assert.equal(result.bus_traffic.rs485_poll_per_second == null, true);
  assert.notEqual(result.temperature_humidity.status, 'ok');
});
