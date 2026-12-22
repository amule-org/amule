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
    row(5, 'sample-disguised.webm', 1, {
      alternate_names: [{ ecid: 5, name: 'sample-disguised.webm.EXE', sources: { total: 1, complete: 1 } }],
    }),
  ];
  await page.route('**/api/v1/**', async route => {
    const req = route.request();
    const endpoint = new URL(req.url()).pathname.replace('/api/v1/', '');
    let body = {};
    if (endpoint === 'auth/session') body = { role: 'admin' };
    if (endpoint === 'events') return route.fulfill({ contentType: 'text/event-stream', body: ': connected\n\n' });
    if (endpoint === 'categories') body = { categories: [{ index: 0, name: 'Default' }] };
    if (endpoint === 'status') body = { ec_connected: true, search_metadata_supported: true };
    if (endpoint === 'search') body = { searches: [
      { search_id: 7, query: 'samples', type: 'global', state: 'finished', result_count: fixtures.length },
      { search_id: 8, query: 'second', type: 'global', state: 'finished', result_count: fixtures.length },
    ] };
    if (/^search\/\d+\/results$/.test(endpoint)) body = { results: fixtures, progress: { state: 'finished', type: 'global' } };
    if (req.method() === 'POST' && endpoint.endsWith('/download')) sent.push(endpoint);
    await route.fulfill({ json: body });
  });
  await page.goto(server.origin + '/#/search');
  await page.getByRole('tab', { name: /samples/ }).click();
  const box = (name) => page.locator('input[name="' + name + '"]');
  const present = async (name, yes) => {
    const text = page.getByText(name, { exact: true }).first();
    await text.waitFor({ state: yes ? 'visible' : 'hidden' });
  };
  await present('sample-good.webm', true);
  await present('sample-unknown.webm', true);
  await present('sample-rated.webm', true);
  await present('sample-noted.webm', true);
  await page.locator('input[title="Select all"]').check();
  await page.getByText('Selected 5', { exact: true }).waitFor();
  await box('complete_only').check();
  await present('sample-unknown.webm', false);
  await present('sample-rated.webm', true);
  await box('hide_reported').check();
  await present('sample-rated.webm', false);
  await present('sample-noted.webm', false);
  await box('hide_executable').check();
  await present('sample-good.webm', true);
  await page.getByText('Selected 1', { exact: true }).waitFor();
  // The grouped row's main and alternate name are both filtered, even if its
  // main advertised filename looks like a video.
  await page.locator('select[name="alt_name"]').waitFor({ state: 'hidden' });
  await box('complete_only').uncheck();
  await present('sample-unknown.webm', true);
  // A result hidden by a filter is not implicitly re-selected on reappearance.
  await page.getByText('Selected 1', { exact: true }).waitFor();
  await page.getByRole('tab', { name: /second/ }).click();
  await present('sample-rated.webm', true);
  assert.equal(await box('hide_reported').isChecked(), false);
  await page.getByRole('tab', { name: /samples/ }).click();
  await present('sample-rated.webm', false);
  assert.equal(await box('hide_reported').isChecked(), true);
  assert.equal(await box('hide_executable').isChecked(), true);
  assert.deepEqual(errors, []);
  assert.deepEqual(sent, []);
  console.log('PASS: independent, opt-in per-tab complete-source, invalid-report and executable-name filters');
  await page.close();
});
