// Run after scripts/embed_web.py, using Playwright installed locally.
const { chromium } = require('playwright');
const fs = require('node:fs');
const { gunzipSync } = require('node:zlib');
const assert = require('node:assert/strict');
const path = require('node:path');
const root = path.join(__dirname, '../web');
let source = fs.readFileSync(path.join(root, 'index.html'), 'utf8');
for (const name of ['space', 'plex']) {
  const font = 'fonts/' + name + '.woff2';
  const data = fs.readFileSync(path.join(root, font)).toString('base64');
  source = source.replace(font, 'data:font/woff2;base64,' + data);
}
let embedded = source;
if (!process.env.SOURCE_ONLY) {
  const header = fs.readFileSync(path.join(__dirname, '../firmware/MimoPocket/WebPage.h'), 'utf8');
  embedded = gunzipSync(Buffer.from(header.match(/0x[0-9a-f]{2}/g).map(Number))).toString();
  assert(embedded.startsWith(source));
}
const base = 'http://mimo.local/';
const status = { deviceId:'aabbcc112233', revision:0, storageReady: true, canRecord: true, micReady: true, sd: true, total: 1024**3, used: 390224005, peak: 7000,
  ms: 0, recording: false, battery: { estimated: true, present: true, charging: true, usb: false, percent: 73 } };
const output = { brightness: 70, volume: 35, batteryStandby: 1, release: 10000, round: true };
const mocks = { status, output, settings: { useSd: 1 }, 'web-login': { enabled: false, username: '' },
  network: { state: 'setup', setup: true }, 'output/test': { played: true }, 'device-tags': ['Memo'],
  recordings: [{ id: '1797192690_0004', ms: 78000 }, { id: '1797100040_0003', ms: 24000 }] };
async function test(browser) {
  const page = await browser.newPage({ viewport: { width: 1440, height: 960 } });
  page.setDefaultTimeout(4500);
  const errors = [];
  let off = false, failNext = false;
  page.on('pageerror', err => errors.push(err.message));
  await page.route('**/*', route => {
    const url = route.request().url();
    assert(url.startsWith(base), url);
    const file = url.slice(base.length);
    if (!file) return route.fulfill({ body: embedded, contentType: 'text/html; charset=utf-8' });
    assert(file.startsWith('api/'), 'Unexpected network request: ' + file);
    const name = file.slice(4);
    if (off) return route.abort();
    if (name.startsWith('audio?')) {
      assert.equal(route.request().method(),'DELETE');
      const q = new URL(url).searchParams;
      assert.equal(q.get('device'),status.deviceId);
      assert.equal(q.get('sd'),'1');
      assert.equal(+q.get('rev'),status.revision);
      const i=mocks.recordings.findIndex(c=>c.id===q.get('id'));
      assert(i>=0);
      if (failNext) {
        failNext=false;
        return route.fulfill({ status:409,json:{error:'Synchronisierung aktiv.'}});
      }
      mocks.recordings.splice(i,1);
      status.revision++;
      return route.fulfill({json:{}});
    }
    if (name === 'start') {
      status.recording = true;
      status.canRecord = false;
      status.ms = 88000;
      return route.fulfill({ json: {} });
    }
    if (name === 'stop') {
      off = true;
      return route.fulfill({ json: {} });
    }
    if (name === 'recordings') assert(status.storageReady);
    if (name === 'device-tags' && route.request().method() === 'POST')
      mocks[name] = [...new URLSearchParams(route.request().postData()).values()].filter(Boolean);
    if (name === 'settings') assert(!output.round);
    if (name === 'output' && route.request().method() === 'POST') {
      for (const [key, value] of new URLSearchParams(route.request().postData())) output[key] = Number(value);
    }
    assert(name in mocks, name);
    return route.fulfill({ json: mocks[name] });
  });
  const shot = async name => {
    await page.evaluate(() => document.fonts.ready);
    assert(await page.evaluate(() => [...document.fonts].filter(font => font.status === 'loaded').length === 2));
    assert(await page.evaluate(() => document.documentElement.scrollWidth <= innerWidth));
    assert(!/USB|Interner|Speicherort/.test(await page.locator('body').innerText()));
    if (process.env.SHOTS) await page.screenshot({ path: path.join(process.env.SHOTS, 'config_page.'+name+'.png'), fullPage:true });
  };
  await page.goto(base);
  await page.waitForSelector('.charging');
  await page.waitForSelector('.clip');
  await shot('desktop');
  const originals = [...mocks.recordings];
  mocks.recordings.unshift({id:'0000000000-00000001',ms:4400,sequence:2});
  mocks.recordings.push({id:'0000000000-ffffffff',ms:2200,sequence:1},{id:'0000000000-12341234',ms:3100});
  await page.reload();
  await page.waitForSelector('.clip');
  const labels=await page.locator('.clip').allTextContents();
  assert(labels[0].includes('00000001') && labels[1].includes('ffffffff') && labels[2].includes('12341234'));
  mocks.recordings = [...originals];
  mocks.recordings.push({id:'1797100041-00000001',ms:1700});
  await page.reload();
  await page.click('#edit');
  await page.locator('#clips input').nth(0).check();
  await page.locator('#clips input').nth(2).check();
  page.once('dialog',d=>d.dismiss());
  await page.click('#delete-selection');
  assert.equal(mocks.recordings.length,3);
  page.once('dialog',d=>d.accept());
  await page.click('#delete-selection');
  await page.waitForFunction(()=>document.querySelectorAll('.clip').length===1);
  assert.equal(mocks.recordings[0].ms,1700);
  await page.click('#edit');
  await page.click('#select-all');
  failNext=true;
  page.once('dialog',d=>d.accept());
  await page.click('#delete-selection');
  await page.getByText(/0 von 1 Löschungen/).waitFor();
  assert.equal(mocks.recordings.length,1);
  await page.click('#edit');
  await page.click('#select-all');
  page.once('dialog',d=>d.accept());
  await page.click('#delete-selection');
  await page.getByText('Hier erscheinen deine gespeicherten Aufnahmen.').waitFor();
  assert.equal(mocks.recordings.length,0);
  mocks.recordings=originals;
  await page.reload();
  await page.waitForSelector('.clip');
  await page.click('#settings-button');
  await page.waitForSelector('#settings-dialog');
  await page.waitForSelector('#device-tags-form');
  assert.equal(await page.inputValue('[name=tag0]'), 'Memo');
  await page.fill('[name=tag1]', 'Idee');
  await page.click('#save-device-tags');
  await page.getByText('Tags gespeichert.').waitFor();
  assert.deepEqual(mocks['device-tags'], ['Memo','Idee']);
  assert(await page.isHidden('#settings-form'));
  await shot('settings');
  assert.equal(await page.innerText('#ota-version'), '1.0.0');
  const bytes = Buffer.alloc(512);
  bytes.write('MIMO146C');
  bytes.writeUInt32LE(10000,8);
  bytes.writeUInt32LE(420,12);
  const select = async () => page.setInputFiles('#ota-file',{name:'test.mimo',mimeType:'application/octet-stream',buffer:bytes});
  await select();
  await page.getByText(/bereits installiert/).waitFor();
  assert(await page.isDisabled('#ota-submit'));
  bytes.writeUInt32LE(10001,8);
  await select();
  await page.getByText(/Version 1.0.1 bereit/).waitFor();
  assert(await page.isEnabled('#ota-submit'));
  page.once('dialog', d=>d.accept());
  await page.route('**/api/firmware',route=>{
    assert.equal(route.request().headers()['x-mimo-pocket-request'],'1');
    assert(route.request().postDataBuffer().includes(bytes));
    return route.fulfill({ status:400,json:{error:'Signatur ungültig.'} });
  });
  await page.click('#ota-submit');
  await page.getByText('Signatur ungültig.').waitFor();
  await page.click('input[name=batteryStandby]');
  await page.click('#apply-output');
  await page.getByText('Übernommen.').waitFor();
  assert.equal(output.batteryStandby, 0);
  await page.click('#test-volume');
  await page.getByText('Testton mit 35 %.').waitFor();
  await page.click('#close-settings');
  await page.setViewportSize({ width: 390, height: 844 });
  await shot('mobile');
  await page.click('#network-button');
  await page.waitForSelector('#network-form');
  await shot('network');
  await page.click('#close-network');
  await page.click('#settings-button');
  await page.waitForSelector('#settings-dialog');
  await shot('mobile-settings');
  await page.click('#close-settings');
  status.battery.charging = false;
  status.battery.usb = true;
  await page.click('#record');
  await page.waitForSelector('.meter span.active');
  await page.waitForTimeout(140);
  assert(await page.isHidden('.charging'));
  assert(await page.isVisible('.powered svg'));
  assert.match(await page.getAttribute('#battery','title'),/Stromanschluss erkannt/);
  assert(await page.isEnabled('#record'));
  await shot('recording');
  await page.click('#record');
  await page.getByText('Gespeichert', { exact: true }).waitFor();
  await page.waitForTimeout(140);
  await shot('saved');
  off = false;
  status.recording = false;
  status.ms = 0;
  status.canRecord = true;
  status.battery.percent = -1;
  await page.reload();
  await page.getByText('-- %').waitFor();
  await page.setViewportSize({ width: 320, height: 600 });
  await shot('small');
  Object.assign(status, { canRecord: false, storageReady: false, fault: '' });
  await page.reload();
  await page.getByText('microSD fehlt').waitFor();
  assert.match(await page.innerText('#feedback'), /aus.*microSD.*FAT32/);
  assert(await page.isDisabled('#record'));
  assert(await page.isHidden('#storage'));
  await shot('missing');
  await page.click('#settings-button');
  await page.waitForSelector('#settings-dialog');
  assert(await page.isHidden('#settings-form'));
  await page.click('#close-settings');
  await page.click('#network-button');
  await page.waitForSelector('#network-form');
  await page.click('#close-network');
  assert(await page.isVisible('#feedback'));
  Object.assign(status, { storageReady: true, used: status.total, fault: 'microSD voll. Bitte Platz schaffen.' });
  await page.reload();
  await page.waitForSelector('.clip');
  assert.equal(await page.innerText('#state'), 'microSD voll');
  assert.equal(await page.innerText('#feedback'), status.fault);
  assert(await page.isDisabled('#record'));
  assert(await page.isEnabled('.clip button:last-child'));
  await shot('full');
  Object.assign(status, { canRecord: true, used: 0, fault: '' });
  await page.waitForSelector('#record:enabled');
  assert(await page.isHidden('#feedback'));
  Object.assign(status, { canRecord: false, micReady: false });
  await page.reload();
  await page.getByText('Mikrofon fehlt').waitFor();
  assert(await page.isDisabled('#record'));
  assert(await page.isHidden('#feedback'));
  output.round = status.battery.estimated = false;
  delete status.canRecord;
  status.sd = false;
  status.micReady = true;
  mocks.settings.useSd = 0;
  await page.goto(base+'#ausgabe');
  await page.reload();
  await page.waitForSelector('#device-tags-form');
  assert(await page.isVisible('#brightness'));
  assert(await page.isVisible('#settings-form'));
  assert.equal(await page.inputValue('[name=useSd]'), '0');
  assert.equal(await page.innerText('#storage-type'), 'Interner Speicher');
  output.headless = true;
  await page.reload();
  await page.waitForSelector('#pocketHelp');
  assert(await page.isHidden('#device-tags-form'));
  assert(await page.isHidden('#brightness'));
  assert.deepEqual(errors, []);
  console.log('Config page checks passed');
}
chromium.launch({ executablePath: process.env.CHROMIUM }).then(async browser => {
  try { await test(browser); } finally { await browser.close(); }
});
