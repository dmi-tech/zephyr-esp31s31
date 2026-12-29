// Real hardware only: no mocked API, WebSocket, login state or asset responses.
// Required: OTAFLEET_BOARD_URL and an explicit evidence directory.
import assert from 'node:assert/strict';
import {createRequire} from 'node:module';
import {readFile, mkdir, writeFile} from 'node:fs/promises';
import {join} from 'node:path';
import {createHash} from 'node:crypto';
const require = createRequire(import.meta.url);
const {chromium, expect: baseExpect} = require(process.env.OTAFLEET_TEST_PLAYWRIGHT_MODULE || '@playwright/test');
const expect = baseExpect.configure({timeout:30000});
const origin = new URL(process.env.OTAFLEET_BOARD_URL).origin;
const directory = process.env.OTAFLEET_TEST_EVIDENCE_DIR;
assert(directory, 'An explicit evidence directory is required');
const digest = bytes => createHash('sha256').update(bytes).digest('hex');
const expected = new Map();
for (const file of ['index.html','assets/app.js','assets/app.css']) {
  expected.set('/'+file, digest(await readFile(new URL('../dist/'+file, import.meta.url))));
}
await mkdir(directory, {recursive:true, mode:0o700});
const browser = await chromium.launch({headless:true});
const results = [];
const liveness = [];
let previousUptime = 0;
let completed = false;
try {
  for (let run=0; run<5; run++) {
    const mobile = run>=3;
    const context = await browser.newContext({viewport:mobile?{width:390,height:844}:{width:1440,height:1000},
      isMobile:mobile, hasTouch:mobile});
    const page = await context.newPage();
    page.setDefaultTimeout(30000);
    const failures=[], errors=[], transfers=[], checks=[];
    const started=Date.now();
    page.on('pageerror',error=>errors.push(error.message));
    page.on('requestfailed',request=>{
      const path=new URL(request.url()).pathname;
      if(path.startsWith('/assets/')) failures.push({path,error:request.failure()?.errorText});
    });
    page.on('response',response=>{
      const url=new URL(response.url());
      const path=url.pathname==='/'?'/index.html':url.pathname;
      if(url.origin!==origin || !expected.has(path)) return;
      // Attach rejection handling immediately: failure must be reported, not retried.
      checks.push((async()=>{
        assert.equal(response.status(),200,path);
        const body=await response.body();
        const sha256=digest(body);
        assert.equal(sha256,expected.get(path),'Physical browser asset mismatch: '+path);
        transfers.push({path,bytes:body.length,sha256});
      })().catch(error=>failures.push({path,error:error.message})));
    });
    try {
      await page.goto(origin,{waitUntil:'domcontentloaded',timeout:45000});
      await expect(page.getByRole('heading',{name:'Dashboard',exact:true})).toBeVisible();
      // Wait for genuine runtime response, not just the initial loading skeleton.
      await expect(page.getByText('Connecting...', {exact:true})).toHaveCount(0);
      const status = await page.evaluate(async()=>{
        const response=await fetch('/api/status',{cache:'no-store',signal:AbortSignal.timeout(15000)});
        if(!response.ok) throw Error('Physical status HTTP '+response.status);
        return response.json();
      });
      assert.equal(status.sta?.connected,true,'Board Wi-Fi must stay connected');
      assert.equal(status.firmware_version,process.env.OTAFLEET_TEST_VERSION || '1.0.0');
      assert(status.uptime_ms>=previousUptime,'Board rebooted between browser runs');
      previousUptime=status.uptime_ms;
      if (!mobile) {
        for (const [path,title] of [['/connected-device','Connected Device'],['/update-firmware','Firmware Update'],['/about','About']]) {
          await page.getByText(title,{exact:true}).first().locator('..').click();
          await expect(page).toHaveURL(origin+path);
          await expect(page.getByRole('heading',{name:title,exact:true}).first()).toBeVisible();
        }
        await expect(page.getByText(process.env.OTAFLEET_TEST_VERSION || '1.0.0',{exact:true})).toBeVisible();
      }
      await Promise.all(checks);
      for(const path of expected.keys()) assert(transfers.some(t=>t.path===path),'Missing browser asset '+path);
      assert.deepEqual(failures,[]);
      assert.deepEqual(errors,[]);
      await page.screenshot({path:join(directory,`run-${run+1}.png`),fullPage:true});
      results.push({run:run+1,mobile,passed:true,elapsed_ms:Date.now()-started,uptime_ms:status.uptime_ms,transfers});
      console.log(JSON.stringify(results.at(-1)));
    } catch(error) {
      await page.screenshot({path:join(directory,`run-${run+1}-failed.png`),fullPage:true}).catch(()=>{});
      results.push({run:run+1,mobile,passed:false,error:error.message,failures,errors,transfers});
      throw error;
    } finally {await context.close();}
  }
  const seconds=Number(process.env.OTAFLEET_TEST_SOAK_SECONDS || 0);
  assert(Number.isFinite(seconds) && seconds>=0 && seconds<=1800,'Invalid soak duration');
  const end=Date.now()+seconds*1000;
  while(Date.now()<end) {
    const response=await fetch(origin+'/api/status',{headers:{Connection:'close'},signal:AbortSignal.timeout(15000)});
    assert(response.ok,'Liveness status HTTP '+response.status);
    const status=await response.json();
    assert.equal(status.sta?.connected,true);
    assert.equal(status.firmware_version,process.env.OTAFLEET_TEST_VERSION || '1.0.0');
    assert(status.uptime_ms>=previousUptime,'Board rebooted during liveness check');
    previousUptime=status.uptime_ms;
    const sample={at:new Date().toISOString(),uptime_ms:status.uptime_ms};
    liveness.push(sample);console.log(JSON.stringify({stage:'liveness',...sample}));
    await new Promise(resolve=>setTimeout(resolve,Math.min(5000,Math.max(0,end-Date.now()))));
  }
  completed=true;
} finally {
  await browser.close();
  await writeFile(join(directory,'result.json'),JSON.stringify({origin,passed:completed,results,liveness},null,2),{mode:0o600});
}
