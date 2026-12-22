// Run with Node and Playwright installed: node unittests/browser-tests/comment-ratings.cjs
const assert = require('node:assert/strict');
const { staticRoot, importMap, serveStatic, launchBrowser, collectPageErrors, run } = require('./lib/harness.cjs');

// Exercise the actual components used by the search and download detail views,
// without connecting to any eD2K or Kad peer or sharing a real file.
const html = `<!doctype html><html lang="en"><head><meta charset="utf-8">
<link rel="stylesheet" href="/css/app.css"><script type="importmap">${importMap()}</script></head>
<body><div id="comments"></div>
<script type="module">
import { CommentsList } from '/js/components.js';
import { html, render } from '/js/dom.js';
window.showRatings = ratings => render(html\`<\${CommentsList} comments=\${ratings.map((rating, i) => ({ rating, username: 'test-' + i, filename: 'fixture.txt', comment: '' }))} />\`, document.querySelector('#comments'));
window.showRatings([5, 5, 4, 1, 0, -1, 2, 3]);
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
  await page.route('**/api/v1/**', async route => {
    await route.fulfill({ json: {} });
  });
  await page.goto(server.origin);
  await page.waitForFunction(() => window.ready);
  const summary = page.locator('.comments-ratings-summary');
  assert.match(await summary.innerText(), /Ratings received: 6/);
  assert.match(await summary.innerText(), /Invalid \/ Corrupt \/ Fake: 1/i);
  assert.match(await summary.innerText(), /Excellent: 2/);
  await page.evaluate(() => window.showRatings([5, 0, -1]));
  assert.match(await summary.innerText(), /Ratings received: 1/);
  assert.match(await summary.innerText(), /Excellent: 1/);
  assert.equal(await summary.locator('.rating-1, .rating-2, .rating-3, .rating-4').count(), 0);
  assert.equal(await summary.getAttribute('role'), null);
  await page.evaluate(() => window.showRatings([0, -1]));
  assert.equal(await summary.innerText(), 'No ratings received yet.');
  await page.evaluate(() => window.showRatings([]));
  assert.equal(await summary.count(), 0);
  assert.match(await page.locator('#comments').innerText(), /No comments yet/);
  console.log('PASS: rating summaries show only received votes; no-rating and empty states are distinct');

  assert.deepEqual(errors, []);
});
