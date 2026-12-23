// Copyright (c) 2026 aMule Team
// SPDX-License-Identifier: GPL-2.0-or-later
//
// Run with Node and Playwright installed: node unittests/browser-tests/search-canceled-filter.cjs
const assert = require('node:assert/strict');
const { serveStatic, launchBrowser, collectPageErrors, run } = require('./lib/harness.cjs');

run(async () => {
  const server = await serveStatic();
  const browser = await launchBrowser();
  const page = await browser.newPage({ locale: 'en-US', viewport: { width: 1400, height: 900 } });
  page.setDefaultTimeout(10000);
  const errors = collectPageErrors(page);
  const sent = [];
  const row = (n, status, already_downloaded, name = status) => ({
    hash: n.toString(16).padStart(32, '0'), name: name + '.webm', size_bytes: 4096,
    sources: { total: 3, complete: 1 }, rating: 0, status, already_downloaded,
    file_type: 'video', alternate_names: [], comments: [],
  });
  const fixtures = [
    row(1, 'new', false),
    row(2, 'canceled', false),
    row(3, 'queued_canceled', true),
    row(4, 'queued', true),
    row(5, 'downloaded', true),
    row(6, undefined, false, 'unknown'),
  ];
  const kinds = { 7: 'global', 8: 'kad', 9: 'browse' };
  const names = { 7: 'Samples', 8: 'Kad samples', 9: 'Peer files' };

  await page.route('**/api/v1/**', async route => {
    const req = route.request();
    const endpoint = new URL(req.url()).pathname.replace('/api/v1/', '');
    let body = {};
    if (endpoint === 'auth/session') body = { role: 'admin' };
    if (endpoint === 'events') return route.fulfill({ contentType: 'text/event-stream', body: ': connected\n\n' });
    if (endpoint === 'clients') body = { clients: [] };
    if (endpoint === 'categories') body = { categories: [{ index: 0, name: 'Default' }] };
    if (endpoint === 'status') body = { ec_connected: true, search_metadata_supported: true };
    if (endpoint === 'search') body = { searches: Object.keys(kinds).map((id) => ({
      search_id: Number(id), query: names[id], type: kinds[id], state: 'finished', result_count: fixtures.length,
    })) };
    const results = /^search\/(\d+)\/results$/.exec(endpoint);
    if (results) body = {
      results: fixtures, progress: { state: 'finished', type: kinds[results[1]] },
    };
    if (req.method() === 'POST' && endpoint.endsWith('/download')) sent.push(endpoint);
    await route.fulfill({ json: body });
  });

  await page.goto(server.origin + '/#/search');
  const selectTab = (name) => page.getByRole('tab', { name }).click();
  const menu = page.locator('details.search-result-filters');
  const summary = menu.locator('summary');
  const openMenu = async () => {
    if (await menu.getAttribute('open') === null) await summary.click();
  };
  const hideCanceled = menu.getByRole('checkbox', { name: 'Hide canceled files', exact: true });
  const present = async (name, yes) => {
    await page.getByText(name + '.webm', { exact: true }).first()
      .waitFor({ state: yes ? 'visible' : 'hidden' });
  };

  await selectTab(/^Samples/);
  for (const status of ['new', 'canceled', 'queued_canceled', 'queued', 'downloaded', 'unknown']) await present(status, true);
  assert.equal(await summary.textContent(), 'Result filters');
  await page.locator('input[title="Select all"]').check();
  await page.getByText('Selected 6', { exact: true }).waitFor();
  await openMenu();
  assert.equal(await hideCanceled.isChecked(), false);
  await hideCanceled.check();
  await present('canceled', false);
  for (const status of ['new', 'queued_canceled', 'queued', 'downloaded', 'unknown']) await present(status, true);
  assert.equal(await summary.textContent(), 'Result filters (1)');
  await page.getByText('Selected 5', { exact: true }).waitFor();

  // Not Have includes canceled hits by design; the new filter is independent.
  const have = page.locator('select[name="have_filter"]');
  await have.selectOption('not_have');
  for (const status of ['new', 'unknown']) await present(status, true);
  for (const status of ['canceled', 'queued_canceled', 'queued', 'downloaded']) await present(status, false);
  await openMenu();
  await hideCanceled.uncheck();
  await present('canceled', true);
  await page.getByText('Selected 2', { exact: true }).waitFor();
  await hideCanceled.check();
  await present('canceled', false);
  await have.selectOption('all');

  for (const tab of [/Kad samples/, /Peer files/]) {
    await selectTab(tab);
    await present('canceled', true);
    await openMenu();
    assert.equal(await hideCanceled.isChecked(), false);
    await hideCanceled.check();
    await present('canceled', false);
    await present('queued_canceled', true);
  }
  await selectTab(/^Samples/);
  await present('canceled', false);
  await openMenu();
  assert.equal(await hideCanceled.isChecked(), true);

  // The actual Download selected action must never act on a hidden stale row.
  await page.evaluate(async (hashes) => {
    const { searches } = await import('/js/searches.js');
    searches.setUi(7, { selection: new Set(hashes) });
  }, [fixtures[0].hash, fixtures[1].hash]);
  await page.getByText('Selected 1', { exact: true }).waitFor();
  if (await menu.getAttribute('open') !== null) await summary.click();
  const download = page.locator('.pane-toolbar').getByRole('button', { name: 'Download', exact: true });
  await Promise.all([
    // Not waitForRequest: it can return before the route handler has filled `sent`.
    page.waitForResponse(res => res.request().method() === 'POST' && res.url().endsWith('/download')),
    download.click(),
  ]);
  assert.deepEqual(sent, ['search/results/' + fixtures[0].hash + '/download']);
  assert.deepEqual(errors, []);
  console.log('PASS: opt-in canceled-result filter, unknown and queued states retained, independent Not Have filter, per-tab choice and visible-only selection');
  await page.close();
});
