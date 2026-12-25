// Run with Node and Playwright installed: node unittests/browser-tests/upload-queue-tab.cjs
const assert = require('node:assert/strict');
const { setTimeout: delay } = require('node:timers/promises');
const { serveStatic, launchBrowser, collectPageErrors, run } = require('./lib/harness.cjs');

run(async () => {
  const server = await serveStatic();
  const browser = await launchBrowser();
  const page = await browser.newPage({ locale: 'en-US', viewport: { width: 1400, height: 1000 } });
  page.setDefaultTimeout(10000);
  const errors = collectPageErrors(page);
  const now = Math.floor(Date.now() / 1000);
  const clients = [
    {
      ecid: 1, name: 'ActiveUploader', user_hash: '01'.repeat(16), software: 'amule',
      upload_state: 'uploading', download_state: 'idle', ident_state: 'identified',
      upload_file_name: 'a.bin', upload_speed_bytes_per_second: 50000,
      uploaded_bytes_total: 1000, downloaded_bytes_total: 0,
      upload_queue_position: 0, upload_queue_score: 0,
      upload_wait_started_at: null, last_upload_request_at: null, upload_turn_failures: 0,
    },
    {
      ecid: 2, name: 'QueuedLong', user_hash: '02'.repeat(16), software: 'emule',
      upload_state: 'queued', download_state: 'idle', ident_state: 'identified',
      upload_file_name: 'b.bin', upload_speed_bytes_per_second: 0,
      uploaded_bytes_total: 2000, downloaded_bytes_total: 0,
      upload_queue_position: 1, upload_queue_score: 1200,
      upload_wait_started_at: now - 125, last_upload_request_at: now - 90, upload_turn_failures: 2,
    },
    {
      ecid: 3, name: 'QueuedBanned', user_hash: '03'.repeat(16), software: 'emule',
      upload_state: 'banned', download_state: 'idle', ident_state: 'bad_guy',
      upload_file_name: 'c.bin', upload_speed_bytes_per_second: 0,
      uploaded_bytes_total: 0, downloaded_bytes_total: 0,
      upload_queue_position: 2, upload_queue_score: 0,
      upload_wait_started_at: null, last_upload_request_at: null, upload_turn_failures: 1,
    },
    {
      ecid: 4, name: 'QueuedShort', user_hash: '04'.repeat(16), software: 'amule',
      upload_state: 'queued', download_state: 'idle', ident_state: 'identified',
      upload_file_name: 'd.bin', upload_speed_bytes_per_second: 0,
      uploaded_bytes_total: 500, downloaded_bytes_total: 0,
      upload_queue_position: 3, upload_queue_score: 300,
      upload_wait_started_at: now - 30, last_upload_request_at: now - 30, upload_turn_failures: 0,
    },
  ];
  await page.route('**/api/v1/**', async route => {
    const endpoint = new URL(route.request().url()).pathname.replace('/api/v1/', '');
    let body = {};
    switch (endpoint) {
      case 'auth/session': body = { role: 'admin' }; break;
      case 'events': await route.fulfill({ contentType: 'text/event-stream', body: ': connected\n\n' }); return;
      case 'status': body = { ec_connected: true }; break;
      case 'clients': body = { clients }; break;
      case 'clients/2': body = { ...clients[1], high_id: false }; break;
      case 'known_clients': body = { known_clients: [] }; break;
      case 'chats': body = { chats: [] }; break;
      case 'preferences': body = { geoip: { supported: false } }; break;
    }
    await route.fulfill({ json: body });
  });
  await page.goto(`${server.origin}/#/clients`);
  await page.locator('#view .clients-fill').waitFor();

  const tabByPrefix = text => page.getByRole('tab', { name: new RegExp('^' + text) });
  await page.getByRole('tab', { name: /^Queue\s*3$/ }).waitFor();
  assert.match(await tabByPrefix('Uploading').innerText(), /1/);
  assert.match(await tabByPrefix('Queue').innerText(), /3/);

  await tabByPrefix('Queue').click();
  const rowsText = async () => page.locator('tbody tr:not(.spacer)').allInnerTexts();
  let rows = await rowsText();
  assert.equal(rows.length, 3);
  assert.ok(rows[0].includes('QueuedLong'));
  assert.ok(rows[1].includes('QueuedShort'));
  assert.ok(rows[2].includes('QueuedBanned'));

  // First click sorts ascending (missing, shortest, longest); second click descending (longest, shortest, missing).
  const waitHeader = page.getByRole('columnheader', { name: 'Wait time' });
  await waitHeader.click();
  rows = await rowsText();
  assert.ok(rows[0].includes('QueuedBanned'), 'missing wait time should be first ascending');
  assert.ok(rows[1].includes('QueuedShort'), 'shorter wait should be second ascending');
  assert.ok(rows[2].includes('QueuedLong'), 'longest wait should be last ascending');

  await waitHeader.click();
  rows = await rowsText();
  assert.ok(rows[0].includes('QueuedLong'), 'longest wait should be first descending');
  assert.ok(rows[1].includes('QueuedShort'), 'shorter wait should be second descending');
  assert.ok(rows[2].includes('QueuedBanned'), 'missing wait time should be last descending');

  // Detail panel shows queue fields and Wait time ticks forward.
  await page.locator('tbody tr:not(.spacer)', { hasText: 'QueuedLong' }).click();
  const detail = page.locator('.split-bottom');
  await detail.waitFor();
  await detail.getByText(/^00:02:/).waitFor();
  const before = await detail.innerText();
  assert.ok(before.includes('00:02:'), `expected ticking wait time in detail: ${before}`);
  await delay(1300);
  const after = await detail.innerText();
  assert.notEqual(after, before, 'detail panel wait time should tick');

  assert.deepEqual(errors, []);
  console.log('PASS: Web UI Queue tab counts, banned peer, sort order and ticking detail panel');
});
