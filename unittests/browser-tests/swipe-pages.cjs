// Run with Node and Playwright installed: node unittests/browser-tests/swipe-pages.cjs
const assert = require('node:assert/strict');
const { setTimeout: delay } = require('node:timers/promises');
const { serveStatic, launchBrowser, collectPageErrors, run } = require('./lib/harness.cjs');

run(async () => {
  const server = await serveStatic();
  const browser = await launchBrowser();
  const page = await browser.newPage({ locale: 'en-US', viewport: { width: 1400, height: 1000 } });
  page.setDefaultTimeout(10000);
  const errors = collectPageErrors(page);
  await page.route('**/api/v1/**', async route => {
    const endpoint = new URL(route.request().url()).pathname.replace('/api/v1/', '');
    let body = {};
    switch (endpoint) {
      case 'auth/session': body = { role: 'admin' }; break;
      case 'events': await route.fulfill({ contentType: 'text/event-stream', body: ': connected\n\n' }); return;
      case 'categories': body = { categories: [{ index: 0, name: 'Default' }] }; break;
      case 'status': body = { ec_connected: true }; break;
      case 'downloads': body = { downloads: [] }; break;
      case 'servers': body = { servers: [] }; break;
      case 'clients': body = { clients: [] }; break;
      case 'known_clients': body = { known_clients: [] }; break;
      case 'chats': body = { chats: [] }; break;
      case 'search': body = { searches: [] }; break;
      case 'shared_files': body = { shared_files: [] }; break;
    }
    await route.fulfill({ json: body });
  });

  await page.goto(`${server.origin}/#/downloads`);
  await page.locator('#view .split-view').waitFor();
  // On the toolbar, where nothing scrolls sideways: a page's own wide table would keep the gesture.
  await page.mouse.move(700, 20);
  const hash = () => page.evaluate(() => location.hash);
  // The trackpad keeps sending events after the fingers lift; wait them out
  // before the next gesture.
  const settle = () => delay(900);
  const wheel = async (dx, dy = 0) => { await page.mouse.wheel(dx, dy); await delay(100); };

  await wheel(150);
  assert.equal(await hash(), '#/shared');
  await wheel(150);
  assert.equal(await hash(), '#/shared', 'the tail of one gesture does not move a second time');
  await settle();
  await wheel(150);
  assert.equal(await hash(), '#/clients');
  await settle();
  await wheel(-150);
  assert.equal(await hash(), '#/shared');
  console.log('PASS: a sideways scroll moves to the next or previous page of the toolbar');

  await settle();
  await wheel(0, 300);
  await wheel(40, 300);
  assert.equal(await hash(), '#/shared', 'a vertical scroll does not change page');
  await wheel(70);
  await wheel(70);
  assert.equal(await hash(), '#/clients', 'small steps of one gesture add up');
  console.log('PASS: vertical scrolling is left alone and small sideways steps add up');

  await page.goto(`${server.origin}/#/networks`);
  await page.locator('#view .net-split').waitFor();
  await settle();
  await wheel(-150);
  assert.equal(await hash(), '#/networks', 'no page before the first one');
  console.log('PASS: the first page has no page before it');

  await page.evaluate(() => {
    const strip = document.createElement('div');
    strip.id = 'wide-strip';
    strip.style.cssText = 'position:fixed;top:300px;left:100px;width:300px;height:100px;overflow-x:auto;background:#ccc;z-index:9';
    strip.innerHTML = '<div style="width:2000px;height:50px"></div>';
    document.body.appendChild(strip);
  });
  await page.mouse.move(200, 330);
  await settle();
  await wheel(150);
  assert.equal(await hash(), '#/networks', 'a wide table scrolls instead of changing page');
  assert.ok(await page.locator('#wide-strip').evaluate(el => el.scrollLeft > 0), 'the wide strip scrolled');
  console.log('PASS: something that can scroll sideways keeps the gesture');

  // A flick keeps sending events after the strip reaches its end (1700 px of
  // travel, 150 px a step): they belong to the strip and do not change the page.
  for (let i = 0; i < 16; i++) { await page.mouse.wheel(150, 0); await delay(60); }
  await delay(100);
  assert.ok(await page.locator('#wide-strip').evaluate(el => el.scrollLeft >= el.scrollWidth - el.clientWidth - 1),
    'the strip reached its end');
  assert.equal(await hash(), '#/networks', 'the tail of a flick that scrolled a table does not change the page');
  console.log('PASS: a flick that scrolls a table to its end stays on the table');

  // A new gesture on a table already at its edge changes the page.
  await settle();
  await wheel(150);
  assert.equal(await hash(), '#/search', 'a new gesture at the edge changes the page');
  console.log('PASS: a new gesture on a table at its edge changes the page');

  // A dialog keeps the page where it is, and the swipe is still cancelled so
  // the browser does not go back in history.
  await page.evaluate(() => {
    window.__wheelPrevented = [];
    window.addEventListener('wheel', e => window.__wheelPrevented.push(e.defaultPrevented), { passive: true });
    const overlay = document.createElement('div');
    overlay.className = 'modal-overlay';
    document.body.appendChild(overlay);
  });
  await page.mouse.move(700, 20);
  await settle();
  await wheel(150);
  assert.equal(await hash(), '#/search', 'a swipe does not change the page under a dialog');
  assert.deepEqual(await page.evaluate(() => window.__wheelPrevented), [true], 'the swipe is still cancelled');
  await page.evaluate(() => document.querySelector('.modal-overlay').remove());
  await settle();
  await wheel(150);
  assert.equal(await hash(), '#/downloads', 'the swipe works again once the dialog is closed');
  console.log('PASS: a dialog keeps the page where it is');

  assert.deepEqual(errors, []);
  await page.close();
});
