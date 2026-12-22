// Run with Node and Playwright installed: node unittests/browser-tests/complete-rating.cjs
// Exercise both real WebUI detail panels with an offline API fixture. No peer
// connection, download or external network access is required.
const assert = require('node:assert/strict');
const { serveStatic, launchBrowser, importMap, collectPageErrors, run } = require('./lib/harness.cjs');

run(async () => {
  const hash = 'a'.repeat(32);
  let file = { hash, name: 'synthetic.bin', status: 'downloading', incomplete: true,
    size_bytes: 20_000_000, completed_bytes: 10_000_000, my_comment: '', my_rating: 0,
    rating_allowed: false, progress: { percent: 50, parts: [{ state: 'complete' }] } };
  const sent = [];
  const server = await serveStatic(undefined, { handler(req, res, url) {
    if (url.pathname !== '/fixture') return false;
    res.setHeader('Content-Type', 'text/html');
    res.end(`<!doctype html><link rel="stylesheet" href="/css/app.css">
      <script type="importmap">${importMap()}</script><div id="view"></div>
      <script type="module">
        import { html, render } from '/js/dom.js';
        import { store } from '/js/store.js';
        import { DownloadDetail } from '/js/views/download-detail.js';
        import { SharedDetail } from '/js/views/shared-detail.js';
        window.mount = (kind, f) => {
          store.set(kind, [f]);
          const View = kind === 'downloads' ? DownloadDetail : SharedDetail;
          render(html\`<\${View} hash=\${f.hash} />\`, document.getElementById('view'));
        };
        window.update = (kind, f) => store.set(kind, [f]);
      </script>`);
    return true;
  }});
  const browser = await launchBrowser();
  const page = await browser.newPage({ locale: 'en-US' });
  page.setDefaultTimeout(10000);
  const errors = collectPageErrors(page);
  await page.route('**/api/v1/**', async route => {
    const req = route.request();
    if (req.method() === 'PATCH') {
      sent.push({ path: new URL(req.url()).pathname, body: req.postDataJSON() });
      await route.fulfill({ json: file }); return;
    }
    await route.fulfill({ json: req.url().endsWith('/comments') ? { comments: [] } : file });
  });
  const score = page.locator('select[name="rating"]');
  const comment = page.locator('textarea[name="comment"]');
  const save = page.getByRole('button', { name: 'Save', exact: true });
  const wait = async (control, enabled) => {
    const deadline = Date.now() + 5000;
    while ((await control.isEnabled()) !== enabled && Date.now() < deadline)
      await new Promise(resolve => setTimeout(resolve, 20));
    assert.equal(await control.isEnabled(), enabled);
  };
  const submit = async (kind, expected) => {
    const [request] = await Promise.all([
      page.waitForRequest(r => r.method() === 'PATCH'), save.click(),
    ]);
    assert.ok(new URL(request.url()).pathname.endsWith('/' + kind + '/' + hash));
    assert.deepEqual(request.postDataJSON(), expected);
  };
  for (const kind of ['downloads', 'shared']) {
    file = { ...file, rating_allowed: false, status: 'downloading', incomplete: true,
      completed_bytes: 10_000_000, my_comment: '', my_rating: 0,
      progress: { percent: 50, parts: [{ state: 'complete' }] } };
    await page.goto(server.origin + '/fixture');
    await page.waitForFunction(() => !!window.mount);
    await page.evaluate(({ kind, file }) => window.mount(kind, file), { kind, file });
    await page.getByRole('tab', { name: 'Comments' }).click();
    await score.waitFor();
    assert.equal(await score.isDisabled(), true);
    assert.equal(await comment.isEnabled(), true);
    assert.match(await page.locator('.comment-editor-hint').innerText(), /complete/);
    await comment.fill('synthetic warning');
    await submit(kind, { my_comment: 'synthetic warning', my_rating: 0 });
    console.log('PASS:', kind, 'shared partial file: only comment/reset allowed');

    file = { ...file, status: 'completing', completed_bytes: file.size_bytes,
      progress: { percent: 100 }, rating_allowed: false };
    await page.evaluate(({kind, file}) => window.update(kind, file), {kind, file});
    await wait(score, false);
    file = { ...file, status: 'completed', incomplete: false, rating_allowed: true };
    await page.evaluate(({kind, file}) => window.update(kind, file), {kind, file});
    await wait(score, true);
    for (const value of ['1', '5', '0']) {
      await score.selectOption(value);
      await submit(kind, { my_comment: 'synthetic warning', my_rating: Number(value) });
    }
    console.log('PASS:', kind, '100% completing remains blocked; finalized file allows scores 1, 5 and reset');

    file = { ...file, rating_allowed: false };
    await page.evaluate(({kind, file}) => window.update(kind, file), {kind, file});
    await wait(score, false);
    assert.equal(await score.inputValue(), '0');
    await submit(kind, { my_comment: 'synthetic warning', my_rating: 0 });
    console.log('PASS:', kind, 'corruption revokes rating without blocking unrated warning');
  }
  assert.equal(sent.length, 10);
  assert.deepEqual(errors, []);
});
