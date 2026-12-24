// Run with Node and Playwright installed: node unittests/browser-tests/detail-selection.cjs
const assert = require('node:assert/strict');
const { serveStatic, launchBrowser, collectPageErrors, run } = require('./lib/harness.cjs');

const hashes = ['a'.repeat(32), 'b'.repeat(32), 'c'.repeat(32)];
const files = hashes.map((hash, i) => ({
  hash, name: 'File ' + (i + 1), status: 'waiting', priority: 'normal',
  priority_auto: false, category_index: 0, size_bytes: 4096,
  file_type: 'document', sources: {}, progress: { percent: 0, parts: [] },
  my_comment: '', my_rating: 0,
}));
const clients = hashes.map((user_hash, i) => ({
  ecid: i + 1, user_hash, name: 'Client ' + (i + 1), download_state: 'idle',
  upload_state: 'idle', connected: true,
}));

// Do not leave a test hung if a regression prevents the expected GET.
async function waitForGate(delayed) {
  let timer;
  try {
    await Promise.race([delayed.requested, new Promise((_, reject) => {
      timer = setTimeout(() => reject(new Error('detail request was not made')), 5000);
    })]);
  } finally {
    clearTimeout(timer);
  }
}

function gate() {
  let seen, release;
  const requested = new Promise(resolve => { seen = resolve; });
  const result = new Promise(resolve => { release = resolve; });
  return { requested, seen, result, release };
}

run(async () => {
  const server = await serveStatic();
  const browser = await launchBrowser();
  const failures = [];
  for (const resource of ['downloads', 'shared', 'clients']) {
    const page = await browser.newPage({ locale: 'en-US', viewport: { width: 1400, height: 1000 } });
    page.setDefaultTimeout(5000);
    const errors = collectPageErrors(page);
    const rows = resource === 'clients' ? clients : files;
    const ids = resource === 'clients' ? clients.map(c => String(c.ecid)) : hashes;
    const blocked = new Map();
    const mutations = [];
    const detailEndpoint = i => resource + '/' + ids[i];
    const hold = i => {
      const delayed = gate();
      blocked.set(detailEndpoint(i), delayed);
      return delayed;
    };

    await page.route('**/api/v1/**', async route => {
      const endpoint = new URL(route.request().url()).pathname.replace('/api/v1/', '');
      if (route.request().method() !== 'GET') {
        mutations.push(endpoint);
        await route.fulfill({ json: {} });
        return;
      }
      if (endpoint === 'events') {
        await route.fulfill({ contentType: 'text/event-stream', body: ': connected\n\n' });
        return;
      }
      let body = {};
      switch (endpoint) {
        case 'auth/session': body = { role: 'admin' }; break;
        case 'status': body = { ec_connected: true }; break;
        case 'downloads': body = { downloads: files }; break;
        case 'shared': body = { shared: files }; break;
        case 'clients': body = { clients }; break;
        case 'categories': body = { categories: [{ index: 0, name: 'Default' }] }; break;
        case 'chats': body = { chats: [] }; break;
        case 'known_clients': body = { known_clients: [] }; break;
        default: {
          const index = ids.findIndex(id => endpoint === resource + '/' + id);
          if (index >= 0) {
            const delayed = blocked.get(endpoint);
            if (delayed) {
              delayed.seen();
              const status = await delayed.result;
              if (status !== 200) {
                await route.fulfill({ status, json: { error: { code: 'not_found' } } });
                return;
              }
            }
            body = rows[index];
          }
        }
      }
      await route.fulfill({ json: body });
    });

    try {
      await page.goto(server.origin + '/#/' + resource);
      const select = i => page.locator('.split-top').getByText(rows[i].name, { exact: true }).click();
      const panel = page.locator('.split-bottom .detail-panel');
      const title = panel.locator('.detail-name');
      const expectTitle = async i => {
        await panel.getByText(rows[i].name, { exact: true }).first().waitFor();
        assert.equal(await title.innerText(), rows[i].name);
      };
      const expectLoading = async () => {
        assert.equal(await title.count(), 0, 'old detail must not be visible under a new selection');
        assert.match(await panel.innerText(), /Loading/);
        assert.equal(await panel.locator('button').count(), 0, 'old actions must not be clickable');
      };

      await select(0);
      await expectTitle(0);
      const slow = hold(1);
      await select(1);
      await waitForGate(slow);
      await expectLoading();

      // Switch again while the old request is still in flight. Its completion
      // must not replace the current detail, even after the new response is shown.
      await select(2);
      await expectTitle(2);
      const oldResponse = page.waitForResponse(response =>
        new URL(response.url()).pathname === '/api/v1/' + detailEndpoint(1));
      slow.release(200);
      blocked.delete(detailEndpoint(1));
      await oldResponse;
      await page.evaluate(() => new Promise(resolve => requestAnimationFrame(() => requestAnimationFrame(resolve))));
      assert.equal(await title.innerText(), rows[2].name);
      console.log('PASS: ' + resource + ' hides stale detail and ignores a late response');

      // A refresh of the same selected row should keep the existing panel, so
      // periodic live updates must not flash a loading state.
      const refresh = hold(2);
      await page.evaluate(async key => {
        const { data } = await import('/js/events.js');
        await data.refresh(key);
      }, resource);
      await waitForGate(refresh);
      assert.equal(await title.innerText(), rows[2].name);
      refresh.release(200);
      blocked.delete(detailEndpoint(2));

      // An error belongs to the failed selection too, not the next row.
      const missing = hold(0);
      await select(0);
      await waitForGate(missing);
      missing.release(404);
      blocked.delete(detailEndpoint(0));
      await panel.getByText(/no longer/).waitFor();
      const next = hold(1);
      await select(1);
      await waitForGate(next);
      await expectLoading();
      next.release(200);
      blocked.delete(detailEndpoint(1));
      await expectTitle(1);
      console.log('PASS: ' + resource + ' keeps same-row refreshes and scopes errors to the selected row');

      if (resource === 'downloads') {
        // The details tab contains an action addressed by the selected hash.
        const mutation = page.waitForResponse(response =>
          new URL(response.url()).pathname === '/api/v1/' + detailEndpoint(1) + '/a4af');
        await panel.getByRole('button', { name: 'Swap all A4AF to this file' }).click();
        await mutation;
        assert.deepEqual(mutations, [detailEndpoint(1) + '/a4af']);
        console.log('PASS: download detail command addresses the displayed file');
      } else {
        assert.deepEqual(mutations, []);
      }
      if (resource !== 'clients') {
        const comments = panel.getByRole('tab', { name: 'Comments', exact: true });
        await comments.click();
        await select(2);
        await expectTitle(2);
        assert.equal(await comments.getAttribute('aria-selected'), 'true');
        console.log('PASS: ' + resource + ' keeps the selected detail tab when changing rows');
      }
      assert.deepEqual(errors, []);
    } catch (error) {
      failures.push(resource + ': ' + error.message);
    } finally {
      for (const delayed of blocked.values()) delayed.release(200);
      await page.close();
    }
  }
  assert.deepEqual(failures, []);
});
