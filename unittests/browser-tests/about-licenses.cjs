// Run with Node and Playwright installed: node unittests/browser-tests/about-licenses.cjs
// The About page links to the license texts, also when a reverse proxy serves the WebUI below a path.
const assert = require('node:assert/strict');
const { staticRoot, serveStatic, launchBrowser, collectPageErrors, run } = require('./lib/harness.cjs');

run(async () => {
  const server = await serveStatic(staticRoot, { mounts: { '/amule/': staticRoot } });
  const browser = await launchBrowser();
  const page = await browser.newPage({ locale: 'en-US' });
  page.setDefaultTimeout(10000);
  const errors = collectPageErrors(page);
  await page.route('**/api/v1/**', async route => {
    const endpoint = new URL(route.request().url()).pathname.replace(/^.*\/api\/v1\//, '');
    let body = {};
    switch (endpoint) {
      case 'auth/session': body = { role: 'admin' }; break;
      case 'events': await route.fulfill({ contentType: 'text/event-stream', body: ': connected\n\n' }); return;
      case 'status': body = { ec_connected: true }; break;
      case 'categories': body = { categories: [] }; break;
      case 'version': body = { amuleapi_version: '3.3.0', daemon_version: '3.3.0', api_version: 'v1' }; break;
    }
    await route.fulfill({ json: body });
  });
  for (const base of ['/', '/amule/index.html']) {
    await page.goto(`${server.origin}${base}#/about`);
    const link = page.getByRole('link', { name: 'licenses.txt', exact: true });
    await link.waitFor();
    assert.equal(await link.evaluate(a => a.href), new URL('licenses.txt', server.origin + base).href);
    console.log(`PASS: the About page at ${base} links to the license texts`);
  }
  assert.deepEqual(errors, []);
});
