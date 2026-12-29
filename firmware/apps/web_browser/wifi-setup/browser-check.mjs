// Preview-only QA. All requests are intercepted; no board or production URL.
import assert from 'node:assert/strict';
import { readFile, mkdir } from 'node:fs/promises';
import { createRequire } from 'node:module';
import { dirname, resolve } from 'node:path';

const modules = process.env.OTAFLEET_BROWSER_TEST_MODULES;
const output = process.env.OTAFLEET_BROWSER_TEST_OUTPUT;
if (!modules || !output) throw new Error('Set explicit test module and screenshot directories');
const require = createRequire(resolve(modules, 'package.json'));
const { chromium, webkit } = require('playwright');
const { default: AxeBuilder } = require('@axe-core/playwright');
const pageSource = (await readFile(new URL('./index.html', import.meta.url), 'utf8'))
  .replace('<!--FORM_STATE-->', '<input type=hidden name=nonce value="' + '0'.repeat(64) + '">' +
    '<input type=hidden name=revision value="7">');
await mkdir(output, { recursive: true });
const results = [];
for (const [engine, type] of [['chromium', chromium], ['webkit', webkit]]) {
  const launch = { headless: true };
  // Optional isolated test libraries, without apt-installing on a lab host.
  // Playwright's Linux wrapper replaces LD_LIBRARY_PATH, so use its exact
  // bundled executable and reproduce the documented wrapper environment.
  const libraries = process.env.OTAFLEET_BROWSER_TEST_LIBRARY_PATH;
  if (engine === 'webkit' && process.platform === 'linux' && libraries) {
    const bundle = resolve(dirname(type.executablePath()), 'minibrowser-wpe');
    launch.executablePath = resolve(bundle, 'bin/MiniBrowser');
    launch.env = { ...process.env, WEBKIT_EXEC_PATH: resolve(bundle, 'bin'),
      WEBKIT_INJECTED_BUNDLE_PATH: resolve(bundle, 'lib'),
      WEBKIT_INSPECTOR_RESOURCES_PATH: resolve(bundle, 'share'),
      WEBKIT_FORCE_COMPLEX_TEXT: '1',
      LD_LIBRARY_PATH: `${bundle}/lib:${bundle}/sys/lib:${libraries}` };
  }
  const browser = await type.launch(launch);
  try {
    for (const width of [375, 768, 1440]) {
      const context = await browser.newContext({ viewport: { width, height: 900 } });
      const page = await context.newPage();
      const consoleErrors = [];
      page.on('pageerror', error => consoleErrors.push(error.message));
      let submissions = 0;
      await page.route('**/*', async route => {
        const request = route.request();
        const url = new URL(request.url());
        assert.equal(url.origin, 'https://setup.invalid');
        if (request.method() === 'POST') {
          assert.equal(url.pathname, '/v1/wifi');
          assert.equal(request.headers().origin, 'https://setup.invalid');
          assert.equal(request.headers()['content-type'], 'application/x-www-form-urlencoded');
          const form = new URLSearchParams(request.postData());
          assert.deepEqual([...form.keys()].sort(), ['code', 'dns', 'dns_fallback', 'nonce', 'psk', 'revision', 'ssid']);
          assert.equal(form.get('revision'), '7');
          assert.equal(form.get('ssid'), 'Test WiFi & Lab');
          submissions++;
          await route.fulfill({ status: 202, contentType: 'text/html',
            body: '<h1>Settings saved for testing</h1>' });
          return;
        }
        assert.equal(url.pathname, '/');
        await route.fulfill({ contentType: 'text/html', body: pageSource,
          headers: { 'Cache-Control': 'no-store', 'Content-Security-Policy':
            "default-src 'none'; style-src 'unsafe-inline'; form-action 'self'; frame-ancestors 'none'; base-uri 'none'" } });
      });
      await page.goto('https://setup.invalid/');
      assert.equal(await page.evaluate(() => document.documentElement.scrollWidth <= innerWidth), true);
      const axe = await new AxeBuilder({ page }).withTags(['wcag2a', 'wcag2aa', 'wcag21aa', 'wcag22aa']).analyze();
      assert.deepEqual(axe.violations.map(item => item.id), []);
      await page.screenshot({ path: resolve(output, `${engine}-${width}.png`), fullPage: true });
      await page.getByRole('button', { name: 'Save and test connection' }).click();
      assert.equal(submissions, 0);
      await page.getByLabel('Device setup code').fill('1'.repeat(32));
      await page.getByLabel('New Wi-Fi name (SSID)').fill('Test WiFi & Lab');
      await page.getByLabel('New Wi-Fi password').fill('synthetic-test-only');
      await page.getByRole('button', { name: 'Save and test connection' }).click();
      await page.getByRole('heading', { name: 'Settings saved for testing' }).waitFor();
      assert.equal(submissions, 1);
      assert.deepEqual(consoleErrors, []);
      results.push({ engine, width, layout: 'pass', form: 'pass', axe: 'pass' });
      await context.close();
    }
  } finally { await browser.close(); }
}
console.log(JSON.stringify({ results, visual_baseline: 'inconclusive: no committed baseline',
  physical_phone: 'not tested', device_tls: 'not tested', device_wifi: 'not tested' }, null, 2));
