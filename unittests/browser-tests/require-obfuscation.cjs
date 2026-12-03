// Run with Node and Playwright installed: node unittests/browser-tests/require-obfuscation.cjs
// "Accept only obfuscated connections" asks before it is turned on and says what it costs: Cancel
// leaves it off, Yes turns it on and Apply sends it. Turning it off asks nothing. As in the desktop
// dialog, each box locks the other: "required" is disabled while outgoing obfuscation is off, and
// outgoing obfuscation while "required" is on.
const assert = require('node:assert/strict');
const fs = require('node:fs');
const path = require('node:path');
const { serveStatic, launchBrowser, collectPageErrors, run } = require('./lib/harness.cjs');

run(async () => {
  const server = await serveStatic();
  const browser = await launchBrowser();
  const page = await browser.newPage({ locale: 'en-US', viewport: { width: 1400, height: 1000 } });
  page.setDefaultTimeout(10000);
  const errors = collectPageErrors(page);
  const security = { protocol_obfuscation_enabled: true, obfuscation_requested: true, obfuscation_required: false };
  await page.route('**/api/v1/**', async route => {
    const request = route.request();
    const endpoint = new URL(request.url()).pathname.replace('/api/v1/', '');
    if (endpoint === 'preferences' && request.method() === 'PATCH') {
      Object.assign(security, request.postDataJSON().security || {});
      await route.fulfill({ json: { security } });
      return;
    }
    let body = {};
    switch (endpoint) {
      case 'auth/session': body = { role: 'admin' }; break;
      case 'events': await route.fulfill({ contentType: 'text/event-stream', body: ': connected\n\n' }); return;
      case 'status': body = { ec_connected: true }; break;
      case 'categories': body = { categories: [] }; break;
      case 'preferences': body = { security }; break;
    }
    await route.fulfill({ json: body });
  });

  await page.goto(`${server.origin}/#/preferences`);
  await page.reload();
  await page.locator('#view .prefs-panel').waitFor();
  await page.getByRole('tab', { name: 'Security', exact: true }).click();
  const required = page.getByLabel('Accept only obfuscated connections', { exact: true });
  const outgoing = page.getByLabel('Use obfuscation for outgoing connections', { exact: true });
  const modal = page.locator('.modal');

  await required.click();
  await modal.waitFor();
  assert.match(await modal.locator('.modal-msg').innerText(), /You lose:/);
  if (process.env.AMULE_BROWSER_OUTPUT) {
    fs.mkdirSync(process.env.AMULE_BROWSER_OUTPUT, { recursive: true });
    await modal.screenshot({ path: path.join(process.env.AMULE_BROWSER_OUTPUT, 'require-obfuscation.png') });
  }
  await modal.getByRole('button', { name: 'Cancel', exact: true }).click();
  await modal.waitFor({ state: 'detached' });
  assert.equal(await required.isChecked(), false);
  console.log('PASS: turning it on asks first, and Cancel leaves it off');

  await required.click();
  await modal.getByRole('button', { name: 'Yes', exact: true }).click();
  await modal.waitFor({ state: 'detached' });
  assert.equal(await required.isChecked(), true);
  const [request] = await Promise.all([
    page.waitForRequest(r => r.method() === 'PATCH' && new URL(r.url()).pathname === '/api/v1/preferences'),
    page.getByRole('button', { name: 'Apply', exact: true }).click(),
  ]);
  assert.equal(request.postDataJSON().security?.obfuscation_required, true);
  assert.ok(await outgoing.isDisabled());
  console.log('PASS: Yes turns it on, Apply sends it, and outgoing obfuscation is locked on');

  await required.click();
  assert.equal(await modal.count(), 0);
  assert.equal(await required.isChecked(), false);
  assert.ok(await outgoing.isEnabled());
  console.log('PASS: turning it off asks nothing, and unlocks outgoing obfuscation');

  security.obfuscation_requested = false;
  await page.reload();
  await page.locator('#view .prefs-panel').waitFor();
  await page.getByRole('tab', { name: 'Security', exact: true }).click();
  assert.ok(await required.isDisabled());
  console.log('PASS: with outgoing obfuscation off the box is disabled');

  assert.deepEqual(errors, []);
});
