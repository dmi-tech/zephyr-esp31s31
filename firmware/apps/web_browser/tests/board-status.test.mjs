import assert from 'node:assert/strict';
import { after, test } from 'node:test';
import { getBoardStatus, isReadOnlyDashboard, usesProtectedWiFiSetup,
  assertDashboardMutationAllowed } from '../src/service/boardStatus.ts';

const previousFetch = globalThis.fetch;
after(() => { globalThis.fetch = previousFetch; });
const reply = (body, status = 200) => async () => new Response(JSON.stringify(body), {
  status, headers: { 'content-type': 'application/json' },
});

test('legacy status without explicit capabilities fails closed', async () => {
  globalThis.fetch = reply({status:'ok', model:'legacy-fixture'});
  await assert.rejects(getBoardStatus(), /capabilities/);
  assert.equal(isReadOnlyDashboard({status:'ok'}), true);
  await assert.rejects(assertDashboardMutationAllowed('wifi'), /capabilities/);
  await assert.rejects(assertDashboardMutationAllowed('configuration'), /capabilities/);
});

test('unknown or incomplete status never implies a writable legacy firmware', async () => {
  for (const body of [{}, {status:'error'}, null, [], 'bad',
    {status:'ok',capabilities:null}, {status:'ok',capabilities:[]},
    {status:'ok',capabilities:'bad'}, {status:'ok',capabilities:{read_only:'false'}}]) {
    globalThis.fetch = reply(body);
    await assert.rejects(getBoardStatus(), /capabilities/);
  }
  assert.equal(isReadOnlyDashboard(null), true);
  assert.equal(isReadOnlyDashboard({status:'ok',capabilities:{}}), true);
});

test('capability routes protect Wi-Fi even when unrelated configuration is writable', async () => {
  globalThis.fetch = reply({status:'ok', capabilities:{read_only:false, wifi_configuration:'protected-setup'}});
  assert.equal(usesProtectedWiFiSetup(await getBoardStatus()), true);
  await assert.rejects(assertDashboardMutationAllowed('wifi'), /Read-only/);
  await assertDashboardMutationAllowed('configuration');
  globalThis.fetch = reply({status:'ok', capabilities:{read_only:true}});
  await assert.rejects(assertDashboardMutationAllowed('configuration'), /Read-only/);
});

test('status request is bounded, uncached and rejects transport or JSON failure', async () => {
  globalThis.fetch = async (path, options) => {
    assert.equal(path, '/api/status');
    assert.equal(options.cache, 'no-store');
    assert.ok(options.signal instanceof AbortSignal);
    return new Response('', {status:503});
  };
  await assert.rejects(getBoardStatus(), /unavailable/);
  globalThis.fetch = async () => { throw new Error('network unavailable'); };
  await assert.rejects(getBoardStatus(), /network unavailable/);
  globalThis.fetch = async () => new Response('{');
  await assert.rejects(getBoardStatus(), SyntaxError);
});
