// Run with Node and Playwright installed: node unittests/browser-tests/search-quality-filters.cjs
const assert = require('node:assert/strict');
const { serveStatic, launchBrowser, collectPageErrors, run } = require('./lib/harness.cjs');

run(async () => {
  const server = await serveStatic();
  const browser = await launchBrowser();
  const page = await browser.newPage({ locale: 'en-US', viewport: { width: 1600, height: 1000 } });
  page.setDefaultTimeout(10000);
  const errors = collectPageErrors(page);
  const sent = [];
  const row = (n, name, complete, other = {}) => ({
    hash: n.toString(16).padStart(32, '0'), name, size_bytes: 4096,
    sources: { total: 3, complete }, rating: 0, status: 'new', file_type: 'video',
    alternate_names: [], comments: [], ...other,
  });
  const fixtures = [
    row(1, 'sample-good.webm', 2),
    row(2, 'sample-unknown.webm', 0),
    row(3, 'sample-rated.webm', 1, { rating: 1 }),
    row(4, 'sample-noted.webm', 1, { comments: [{ rating: 1, comment: 'bad' }] }),
    row(5, 'sample-alias.webm', 1, {
      alternate_names: [{ ecid: 5, name: 'sample-alias.webm.HTA', sources: { total: 1, complete: 1 } }],
    }),
    row(6, 'sample-program.webm', 1, { file_type: 'program' }),
    row(7, 'sample-archive.zip', 1, { file_type: 'archive' }),
  ];
  const kinds = { 7: 'global', 8: 'global', 9: 'kad', 10: 'browse' };
  const names = { 7: 'samples', 8: 'second', 9: 'Kad lookup', 10: 'peer listing' };
  await page.route('**/api/v1/**', async route => {
    const req = route.request();
    const endpoint = new URL(req.url()).pathname.replace('/api/v1/', '');
    let body = {};
    if (endpoint === 'auth/session') body = { role: 'admin' };
    if (endpoint === 'events') return route.fulfill({ contentType: 'text/event-stream', body: ': connected\n\n' });
    if (endpoint === 'categories') body = { categories: [{ index: 0, name: 'Default' }] };
    if (endpoint === 'status') body = { ec_connected: true, search_metadata_supported: true };
    if (endpoint === 'search') body = { searches: Object.keys(kinds).map((id) => ({
      search_id: Number(id), query: names[id], type: kinds[id], state: 'finished', result_count: fixtures.length,
    })) };
    const results = /^search\/(\d+)\/results$/.exec(endpoint);
    if (results) {
      const kind = kinds[results[1]];
      body = {
        results: kind === 'kad' || kind === 'browse'
          ? fixtures.map((r) => ({ ...r, sources: { ...r.sources, complete: 0 } })) : fixtures,
        progress: { state: 'finished', type: kind },
      };
    }
    if (req.method() === 'POST' && endpoint.endsWith('/download')) sent.push(endpoint);
    await route.fulfill({ json: body });
  });

  await page.goto(server.origin + '/#/search');
  const selectTab = (name) => page.getByRole('tab', { name }).click();
  const menu = page.locator('details.search-result-filters');
  const summary = menu.locator('summary');
  const openMenu = async () => {
    if (await menu.getAttribute('open') === null) await summary.click();
    assert.notEqual(await menu.getAttribute('open'), null);
  };
  const complete = menu.getByRole('checkbox', { name: 'Only files with a complete source', exact: true });
  const reported = menu.getByRole('checkbox', { name: 'Hide files reported as fake', exact: true });
  const programs = menu.getByRole('checkbox', { name: 'Hide programs', exact: true });
  const present = async (name, yes) => {
    const text = page.getByText(name, { exact: true }).first();
    await text.waitFor({ state: yes ? 'visible' : 'hidden' });
  };

  await selectTab(/samples/);
  await present('sample-good.webm', true);
  await present('sample-unknown.webm', true);
  await present('sample-rated.webm', true);
  await present('sample-noted.webm', true);
  await present('sample-program.webm', true);
  await present('sample-archive.zip', true);
  await page.locator('select[name="alt_name"]').waitFor({ state: 'visible' });
  await page.locator('input[title="Select all"]').check();
  await page.getByText('Selected 7', { exact: true }).waitFor();
  assert.equal(await summary.textContent(), 'Result filters');
  assert.equal(await page.locator('input[name="filter"] + details.search-result-filters').count(), 1);
  assert.equal(await menu.locator('input:visible').count(), 0, 'checkboxes crowd the closed toolbar');
  await summary.press('Enter');
  await complete.waitFor({ state: 'visible' });
  await complete.check();
  await present('sample-unknown.webm', false);
  await present('sample-rated.webm', true);
  await reported.check();
  await present('sample-rated.webm', false);
  await present('sample-noted.webm', false);
  await programs.check();
  await present('sample-good.webm', true);
  await present('sample-archive.zip', true);
  await present('sample-program.webm', false);
  await page.locator('select[name="alt_name"]').waitFor({ state: 'hidden' });
  await page.getByText('Selected 2', { exact: true }).waitFor();
  await complete.uncheck();
  await present('sample-unknown.webm', true);
  // A result hidden by a filter is not implicitly re-selected on reappearance.
  await page.getByText('Selected 2', { exact: true }).waitFor();

  await selectTab(/second/);
  await present('sample-rated.webm', true);
  await openMenu();
  assert.equal(await reported.isChecked(), false);
  assert.equal(await programs.isChecked(), false);
  await selectTab(/samples/);
  await present('sample-rated.webm', false);
  await openMenu();
  assert.equal(await reported.isChecked(), true);
  assert.equal(await programs.isChecked(), true);

  for (const [tab, rated] of [[/Kad lookup/, true], [/peer listing/, false]]) {
    await selectTab(tab);
    await present('sample-unknown.webm', true);
    await openMenu();
    assert.equal(await menu.locator('input[name="complete_only"]').count(), 0);
    assert.equal(await reported.count(), Number(rated));
    assert.equal(await programs.isVisible(), true);
  }
  // Existing tabs can get a different type when the daemon reconciles them.
  // An old checked value must not silently empty a new Kad/peer listing.
  for (const kind of ['kad', 'browse']) {
    await selectTab(/samples/);
    await openMenu();
    await complete.check();
    await present('sample-unknown.webm', false);
    kinds[7] = kind;
    await page.getByRole('button', { name: 'Update results', exact: true }).click();
    await present('sample-unknown.webm', true);
    assert.equal(await menu.locator('input[name="complete_only"]').count(), 0);
    kinds[7] = 'global';
    await page.getByRole('button', { name: 'Update results', exact: true }).click();
    await complete.waitFor({ state: 'visible' });
    assert.equal(await complete.isChecked(), false);
  }

  // Even a stale selection (e.g. a result updates asynchronously) cannot
  // download a row hidden by the program filter.
  await page.evaluate(async (hashes) => {
    const { searches } = await import('/js/searches.js');
    searches.setUi(7, { selection: new Set(hashes) });
  }, [fixtures[0].hash, fixtures[4].hash, fixtures[5].hash]);
  await page.getByText('Selected 1', { exact: true }).waitFor();
  await summary.click();
  const download = page.locator('.pane-toolbar').getByRole('button', { name: 'Download', exact: true });
  await Promise.all([
    page.waitForRequest((req) => req.method() === 'POST' && req.url().endsWith('/download')),
    download.click(),
  ]);
  assert.deepEqual(sent, ['search/results/' + fixtures[0].hash + '/download']);
  assert.deepEqual(errors, []);
  console.log('PASS: compact per-tab filters, native program types and .hta aliases, Kad/browse guards and visible-only selection');
  await page.close();
});
