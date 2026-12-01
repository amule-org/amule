// Run with Node and Playwright installed: node unittests/browser-tests/natt-transport.cjs
// The NAT-T transport preference: hidden for a daemon without NAT traversal, a transport the daemon
// cannot dial shown disabled, and the choice sent on Apply.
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
  let connection = {};
  await page.route('**/api/v1/**', async route => {
    const request = route.request();
    const endpoint = new URL(request.url()).pathname.replace('/api/v1/', '');
    if (endpoint === 'preferences' && request.method() === 'PATCH') {
      Object.assign(connection, request.postDataJSON().connection || {});
      await route.fulfill({ json: { connection } });
      return;
    }
    let body = {};
    switch (endpoint) {
      case 'auth/session': body = { role: 'admin' }; break;
      case 'events': await route.fulfill({ contentType: 'text/event-stream', body: ': connected\n\n' }); return;
      case 'status': body = { ec_connected: true }; break;
      case 'categories': body = { categories: [] }; break;
      case 'preferences': body = { connection }; break;
    }
    await route.fulfill({ json: body });
  });

  // Each daemon state is a fresh load, which opens Preferences on its first tab.
  const openConnection = async state => {
    connection = { ...state };
    await page.goto(`${server.origin}/#/preferences`);
    await page.reload();
    await page.locator('#view .prefs-panel').waitFor();
    await page.getByRole('tab', { name: 'Connection', exact: true }).click();
    await page.locator('legend', { hasText: 'Networks' }).waitFor();
  };
  const group = () => page.getByRole('radiogroup', { name: 'Preferred transport' });
  const apply = async () => {
    const [request] = await Promise.all([
      page.waitForRequest(r => r.method() === 'PATCH' && new URL(r.url()).pathname === '/api/v1/preferences'),
      page.getByRole('button', { name: 'Apply', exact: true }).click(),
    ]);
    return request.postDataJSON();
  };

  await openConnection({ natt_supported: false, natt_utp_supported: false, natt_quic_supported: false,
                         natt_preferred_transport: null });
  assert.equal(await page.locator('legend', { hasText: 'NAT traversal' }).count(), 0);
  assert.equal(await group().count(), 0);
  assert.equal((await apply()).connection?.natt_preferred_transport, undefined);
  console.log('PASS: a daemon without NAT traversal shows and sends no transport preference');

  await openConnection({ natt_supported: true, natt_utp_supported: true, natt_quic_supported: false,
                         natt_preferred_transport: 'utp' });
  await page.locator('legend', { hasText: 'NAT traversal' }).waitFor();
  assert.ok(await group().getByLabel('QUIC', { exact: true }).isDisabled());
  assert.ok(await group().getByLabel('uTP', { exact: true }).isEnabled());
  assert.ok(await group().getByLabel('uTP', { exact: true }).isChecked());
  console.log('PASS: a transport the daemon cannot dial is disabled');

  await openConnection({ natt_supported: true, natt_utp_supported: true, natt_quic_supported: true,
                         natt_preferred_transport: 'quic' });
  assert.ok(await group().getByLabel('QUIC', { exact: true }).isChecked());
  await group().getByLabel('uTP', { exact: true }).check();
  if (process.env.AMULE_BROWSER_OUTPUT) {
    fs.mkdirSync(process.env.AMULE_BROWSER_OUTPUT, { recursive: true });
    await page.locator('fieldset', { has: group() }).screenshot(
      { path: path.join(process.env.AMULE_BROWSER_OUTPUT, 'natt-transport.png') });
  }
  assert.equal((await apply()).connection?.natt_preferred_transport, 'utp');
  console.log('PASS: the chosen transport goes out on Apply');

  assert.deepEqual(errors, []);
});
