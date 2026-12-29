// Built-asset browser regression with simulated device API/WS. NOT physical E2E.
import assert from 'node:assert/strict';
import { createServer } from 'node:http';
import { readFile } from 'node:fs/promises';
import { fileURLToPath } from 'node:url';
import { join, extname } from 'node:path';
import { chromium, expect, test } from '@playwright/test';

const dist = fileURLToPath(new URL('../dist/', import.meta.url));
const server = createServer(async (req, res) => {
  const path = new URL(req.url, 'http://localhost').pathname;
  const file = path.startsWith('/assets/') && !path.includes('..') ? path.slice(1) : 'index.html';
  try {
    const body = await readFile(join(dist, file));
    res.writeHead(200, {'content-type': {'.js':'text/javascript','.css':'text/css','.html':'text/html'}[extname(file)]});
    res.end(body);
  } catch { res.writeHead(404); res.end(); }
});
await new Promise(resolve => server.listen(0, '127.0.0.1', resolve));
const origin = `http://127.0.0.1:${server.address().port}`;
let browser;
const mutations = [];
const errors = [];
const capabilities = {read_only:true,wifi_configuration:'protected-setup',firmware_update:'otafleet-console'};
const status = {status:'ok',firmware_version:'1.0.0',model:'Fixture-board',uptime_ms:7000,
  sta:{connected:true,ip:'192.0.2.7'},capabilities};
const unavailable = {cpu:{status:'Metrics unavailable',available:false,model:'Fixture-board'},
  ram:{status:'Metrics unavailable',available:false},
  temperature_humidity:{status:'Unavailable',available:false},
  bus_traffic:{status:'Unavailable',available:false},transports:[]};

async function fixture({apiFailure=false, runtime=unavailable} = {}) {
  const context = await browser.newContext({viewport:{width:1440,height:1000}});
  const page = await context.newPage();
  page.setDefaultTimeout(5000);
  page.on('pageerror', error => errors.push(error.message));
  await page.route('**/api/**', async route => {
    const request = route.request();
    if (!['GET','HEAD'].includes(request.method())) mutations.push({url:request.url(),method:request.method()});
    const ok = !apiFailure && new URL(request.url()).pathname === '/api/status';
    await route.fulfill({status:ok?200:503,contentType:'application/json',
      body:JSON.stringify(ok?status:{status:'error',code:'unavailable'})});
  });
  await page.routeWebSocket('**/ws-api/**', socket => {
    if (runtime) socket.send(JSON.stringify(runtime));
    else socket.close({code:1011,reason:'Fixture unavailable'});
  });
  await page.goto(`${origin}/index.html`);
  await expect(page.getByRole('heading',{name:'Dashboard',exact:true})).toBeVisible();
  return {page,context};
}

const navigate = async (page, path, navigationLabel, heading = navigationLabel) => {
  await page.getByText(navigationLabel,{exact:true}).first().locator('..').click();
  await expect(page).toHaveURL(new RegExp(`${path}$`));
  await expect(page.getByRole('heading',{name:heading,exact:true}).first()).toBeVisible();
};

test('simulated dashboard remains read-only across supported views', async () => {
try {
  browser = await chromium.launch({headless:true});
  const {page,context} = await fixture();
  await expect(page.getByText('Fixture-board', {exact:true})).toBeVisible();
  await expect(page.getByText('Metrics unavailable',{exact:true})).toHaveCount(2);
  const cpu = page.locator('section').filter({has:page.getByRole('heading',{name:/CPU$/})}).first();
  await expect(cpu).toContainText('Unavailable');
  await expect(cpu).not.toContainText('240');

  await navigate(page,'/connected-device','Connected Device');
  await expect(page.getByText(/hold BOOT for 3 seconds/)).toBeVisible();
  await expect(page.getByText(/exact HTTPS address.*setup card/)).toBeVisible();
  await expect(page.locator('input[type=password]')).toHaveCount(0);
  await navigate(page,'/update-firmware','Firmware Update');
  await expect(page.getByText(/Current version: 1.0.0/)).toBeVisible();
  await expect(page.getByText(/OTAFleet Console/).first()).toBeVisible();
  await expect(page.locator('input[type=file]')).toHaveCount(0);
  await navigate(page,'/device-configuration','Device Configuration');
  await expect(page.getByRole('button',{name:'Apply Configuration'})).toBeDisabled();
  await expect(page.locator('input')).toHaveCount(0);
  await navigate(page,'/gatewayc-config','Gateway Config','Gateway routing');
  await expect(page.getByText(/gateway routing is not supported/)).toBeVisible();
  await expect(page.locator('input')).toHaveCount(0);
  await expect(page.getByRole('button',{name:'Apply Configuration'})).toHaveCount(0);
  await navigate(page,'/logs-and-reports','Logs & Reports');
  await expect(page.getByRole('button',{name:'Update',exact:true})).toBeDisabled();
  await expect(page.getByRole('button',{name:'Download Heatmap Logs'})).toBeDisabled();
  await navigate(page,'/about','About');
  await expect(page.getByText('1.0.0',{exact:true})).toBeVisible();
  await expect(page.getByText(/latest version|25.11.12/)).toHaveCount(0);
  await context.close();
  console.log('PASS simulated read-only: full 7-page navigation, reported version, protected setup, disabled writes, unavailable metrics');

  const failed = await fixture({apiFailure:true,runtime:null});
  await expect(failed.page.getByText(/Live dashboard data is unavailable/)).toBeVisible();
  await navigate(failed.page,'/connected-device','Connected Device');
  await expect(failed.page.getByText(/capabilities unavailable/)).toBeVisible();
  await expect(failed.page.locator('input[type=password]')).toHaveCount(0);
  await navigate(failed.page,'/device-configuration','Device Configuration');
  await expect(failed.page.getByRole('button',{name:'Apply Configuration'})).toBeDisabled();
  await failed.context.close();
  console.log('PASS simulated HTTP 503 and WS failure: no example telemetry, no credential form/configuration writes');

  const measured = await fixture({runtime:{...unavailable,
    cpu:{status:'ok',model:'Fixture-measured-CPU',utilization_percent:37,current_speed_mhz:160,
      tasks:7,uptime:'7s',base_speed_mhz:160,cores:2,reset_reason:'fixture'},
    ram:{status:'ok',in_use_kb:32,usage_percent:25,available_kb:96,free_heap_kb:64,
      total_ram_kb:128,min_free_heap_kb:48,largest_block_kb:16,psram_detected:false}}});
  const measuredCPU = measured.page.locator('section').filter({has:measured.page.getByRole('heading',{name:/CPU$/})}).first();
  await expect(measuredCPU).toContainText('Fixture-measured-CPU');
  await expect(measuredCPU).toContainText('37');
  await expect(measuredCPU).toContainText('160');
  await expect(measuredCPU).toContainText('7s');
  await measured.context.close();
  assert.deepEqual(mutations, []);
  assert.deepEqual(errors, []);
  console.log('PASS simulated reported stats: exact API/WS values rendered; zero mutation requests; zero uncaught browser errors');
} finally {
  await browser?.close();
  await new Promise(resolve => server.close(resolve));
}
});
