// Run with Node and Playwright installed: node unittests/browser-tests/comment-ratings.cjs
const assert = require('node:assert/strict');
const { staticRoot, importMap, serveStatic, launchBrowser, collectPageErrors, run } = require('./lib/harness.cjs');

// Exercise the actual components used by the search and download detail views,
// without connecting to any eD2K or Kad peer or sharing a real file.
const html = `<!doctype html><html lang="en"><head><meta charset="utf-8">
<link rel="stylesheet" href="/css/app.css"><script type="importmap">${importMap()}</script></head>
<body><div id="comments"></div><div id="editor"></div><div id="disabled"></div>
<script type="module">
import { CommentsList, CommentEditor } from '/js/components.js';
import { html, render } from '/js/dom.js';
window.showRatings = ratings => render(html\`<\${CommentsList} comments=\${ratings.map((rating, i) => ({ rating, username: 'test-' + i, filename: 'fixture.txt', comment: '' }))} />\`, document.querySelector('#comments'));
window.showRatings([5, 5, 4, 1, 0, -1, 2, 3]);
render(html\`<\${CommentEditor} kind="shared" hash="fixture" comment="My comment" rating=\${0} />\`, document.querySelector('#editor'));
render(html\`<\${CommentEditor} kind="downloads" hash="incomplete" comment="" rating=\${0} disabled=\${true} />\`, document.querySelector('#disabled'));
window.ready = true;
</script></body></html>`;

run(async () => {
  const server = await serveStatic(staticRoot, { handler: (req, res, url) => {
    if (url.pathname !== '/') return false;
    res.setHeader('Content-Type', 'text/html');
    res.end(html);
    return true;
  }});
  const browser = await launchBrowser();
  const page = await browser.newPage({ locale: 'en-US' });
  const errors = collectPageErrors(page);
  const patches = [];
  await page.route('**/api/v1/**', async route => {
    const request = route.request();
    if (request.method() === 'PATCH') patches.push(request.postDataJSON());
    await route.fulfill({ json: {} });
  });
  await page.goto(server.origin);
  await page.waitForFunction(() => window.ready);
  const summary = page.locator('.comments-ratings-summary');
  assert.match(await summary.innerText(), /Ratings received: 6/);
  assert.match(await summary.innerText(), /Invalid \/ Corrupt \/ Fake: 1/i);
  assert.match(await summary.innerText(), /Excellent: 2/);
  await page.evaluate(() => window.showRatings([0, -1]));
  assert.equal(await summary.innerText(), 'No ratings received yet.');
  await page.evaluate(() => window.showRatings([]));
  assert.equal(await summary.count(), 0);
  assert.match(await page.locator('#comments').innerText(), /No comments yet/);
  console.log('PASS: rating summaries preserve fake reports and exclude unrated comments');

  const editor = page.locator('#editor');
  const good = editor.getByRole('button', { name: 'Good file' });
  const fake = editor.getByRole('button', { name: 'Invalid / corrupt / fake' });
  await good.click();
  assert.equal(await editor.locator('select').inputValue(), '4');
  assert.equal(await good.getAttribute('aria-pressed'), 'true');
  await fake.click();
  assert.equal(await editor.locator('select').inputValue(), '1');
  assert.equal(await fake.getAttribute('aria-pressed'), 'true');
  assert.equal(patches.length, 0, 'shortcuts do not publish until Save is clicked');
  const [request] = await Promise.all([
    page.waitForRequest(r => r.method() === 'PATCH'),
    editor.getByRole('button', { name: 'Save' }).click(),
  ]);
  assert.deepEqual(request.postDataJSON(), { my_comment: 'My comment', my_rating: 1 });
  assert.ok(await page.locator('#disabled').getByRole('button', { name: 'Good file' }).isDisabled());
  assert.ok(await page.locator('#disabled').getByRole('button', { name: 'Invalid / corrupt / fake' }).isDisabled());
  assert.deepEqual(errors, []);
  console.log('PASS: shortcuts select legacy ratings, require Save, and preserve disabled state');
});
