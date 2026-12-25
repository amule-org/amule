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
  // Each regression gets a fresh page so one failure cannot hide another.
  async function check(resource, label, test) {
    const page = await browser.newPage({ locale: 'en-US', viewport: { width: 1100, height: 800 } });
    page.setDefaultTimeout(5000);
    const errors = collectPageErrors(page);
    const rows = resource === 'clients' ? clients : files;
    const ids = resource === 'clients' ? clients.map(c => String(c.ecid)) : hashes;
    const endpointOf = i => resource + '/' + ids[i];
    const pending = new Map(), gates = [];
    let simulate = null;
    const hold = i => {
      const delayed = gate();
      gates.push(delayed);
      const queue = pending.get(endpointOf(i)) || [];
      queue.push(delayed);
      pending.set(endpointOf(i), queue);
      return delayed;
    };
    await page.route('**/api/v1/**', async route => {
      const endpoint = new URL(route.request().url()).pathname.replace('/api/v1/', '');
      if (endpoint === 'events') {
        await route.fulfill({ contentType: 'text/event-stream', body: ': connected\n\n' });
        return;
      }
      const lists = {
        'auth/session': { role: 'admin' }, status: { ec_connected: true },
        downloads: { downloads: files }, shared: { shared: files }, clients: { clients },
        categories: { categories: [{ index: 0, name: 'Default' }] },
      };
      const index = ids.findIndex(id => endpoint === resource + '/' + id);
      if (index < 0) { await route.fulfill({ json: lists[endpoint] || {} }); return; }
      const delayed = pending.get(endpoint)?.shift();
      let reply = { name: rows[index].name, status: 200 };
      if (delayed) {
        delayed.seen();
        reply = await delayed.result;
      } else if (simulate) {
        reply = await simulate(index, reply);
      }
      const status = reply.status || 200;
      if (status !== 200) {
        await route.fulfill({ status, json: { error: { code: 'not_found' } } });
        return;
      }
      // A third item with fewer detail sections exercises scroll clamping.
      const media = resource !== 'clients' && index < 2 ? {
        title: 'Fixture title', artist: 'Fixture artist', album: 'Fixture album',
        duration_seconds: 45, bitrate_kilobits_per_second: 128, codec: 'fixture',
      } : undefined;
      const clientFields = resource === 'clients' && index < 2 ? {
        ed2k_user_id: 12345, high_id: true, ident_state: 'identified',
        ip: '192.0.2.1', port: 4662, kad_port: 4672, country_code: 'FR',
        server_ip: '192.0.2.2', server_port: 4661, server_name: 'Fixture server',
        connection_route: 'dial', software: 'amule', reported_os: 'Linux',
        client_mod_name: 'Fixture mod', source_origin: 'local_server', obfuscation_state: 'enabled',
        download_speed_bytes_per_second: 1024, upload_speed_bytes_per_second: 2048,
        downloaded_bytes_session: 4096, downloaded_bytes_total: 8192,
        uploaded_bytes_session: 4096, uploaded_bytes_total: 8192,
        credit_ratio: 1.0, part_progress_percent: 50, upload_queue_position: 2,
        upload_queue_score: 100, download_file_name: 'Fixture download', upload_file_name: 'Fixture upload',
        friend: false, friend_slot: false, shared_files_browsable: false,
      } : {};
      await route.fulfill({ json: { ...rows[index], media, ...clientFields, name: reply.name || rows[index].name } });
    });
    try {
      await page.goto(server.origin + '/#/' + resource);
      const panel = page.locator('.split-bottom .detail-panel');
      const title = panel.locator('.detail-name');
      const select = i => page.locator('.split-top').getByText(rows[i].name, { exact: true }).click();
      const titled = name => panel.getByText(name, { exact: true }).first().waitFor();
      const refresh = () => page.evaluate(async key => {
        const { data } = await import('/js/events.js');
        await data.refresh(key);
      }, resource);
      const frames = () => page.evaluate(() => new Promise(resolve =>
        requestAnimationFrame(() => requestAnimationFrame(resolve))));
      await select(0);
      await titled(rows[0].name);
      await test({ page, panel, title, select, titled, refresh, frames, hold,
                   endpointOf, setSimulation: fn => { simulate = fn; } });
      assert.deepEqual(errors, []);
      console.log('PASS: ' + resource + ' ' + label);
    } catch (error) {
      const failure = resource + ' ' + label + ': ' + error.message;
      console.error('FAIL: ' + failure);
      failures.push(failure);
    } finally {
      for (const delayed of gates) delayed.release({ status: 200 });
      await page.close();
    }
  }

  for (const resource of ['downloads', 'shared', 'clients']) {
    if (resource !== 'clients') {
      await check(resource, 'preserves both peer filters through loading', async ({ panel, select, titled, hold }) => {
        await panel.getByRole('tab', { name: 'Clients', exact: true }).click();
        const ident = panel.locator('select[name="identity_filter"]');
        const q = panel.locator('input[name="filter"]');
        await ident.selectOption('identified');
        await q.fill('matching peer');
        const delayed = hold(1);
        await select(1);
        await waitForGate(delayed);
        assert.equal(await q.count(), 0, 'old panel must be absent while the row loads');
        delayed.release({ status: 200 });
        await titled(files[1].name);
        assert.equal(await ident.inputValue(), 'identified');
        assert.equal(await q.inputValue(), 'matching peer');
      });
    }

    await check(resource, 'restores details scroll through loading', async ({ panel, select, titled, hold, frames }) => {
      const rows = resource === 'clients' ? clients : files;
      const body = panel.locator('.detail-body');
      // Real scrollable panel at its default split height; the first two
      // items have the same sections, while the third is shorter.
      const position = await body.evaluate(el => {
        el.scrollTop = el.scrollHeight;
        return el.scrollTop;
      });
      assert.ok(position > 0, 'fixture must have a scrollable detail body');
      await frames();
      const delayed = hold(1);
      await select(1);
      await waitForGate(delayed);
      await panel.locator('.placeholder-loading').waitFor();
      delayed.release({ status: 200 });
      await titled(rows[1].name);
      await frames();
      assert.equal(await body.evaluate(el => el.scrollTop), position);

      const shorter = hold(2);
      await select(2);
      await waitForGate(shorter);
      await panel.locator('.placeholder-loading').waitFor();
      shorter.release({ status: 200 });
      await titled(rows[2].name);
      await frames();
      const { top, max } = await body.evaluate(el => ({
        top: el.scrollTop, max: Math.max(0, el.scrollHeight - el.clientHeight),
      }));
      assert.ok(max < position, 'the third fixture must have less scrollable content');
      assert.equal(top, max, 'restored position clamps to the shorter body');
    });

    await check(resource, 'shows responses slower than live updates', async ({ page, select, titled, setSimulation }) => {
      let count = 0;
      setSimulation(async (index, reply) => {
        if (index !== 1) return reply;
        const n = ++count;
        await new Promise(resolve => setTimeout(resolve, 1300));
        return { ...reply, name: reply.name + ' refresh ' + n };
      });
      // Keep the 1000ms ticks running until two delayed detail answers have
      // actually been displayed (a single successful request is not enough).
      await select(1);
      await page.evaluate(async key => {
        const { data } = await import('/js/events.js');
        window.detailTestTimer = setInterval(() => data.refresh(key), 1000);
      }, resource);
      try {
        const name = resource === 'clients' ? clients[1].name : files[1].name;
        await titled(name + ' refresh 1');
        await titled(name + ' refresh 2');
      } finally {
        await page.evaluate(() => clearInterval(window.detailTestTimer));
      }
    });

    await check(resource, 'ignores older success and error after a newer answer', async ({ page, panel, title, select, titled, hold, refresh, frames, endpointOf }) => {
      const slow = hold(1), newer = hold(1);
      await select(1);
      await waitForGate(slow);
      await refresh();
      await waitForGate(newer);
      newer.release({ status: 200, name: 'Newest detail' });
      await titled('Newest detail');
      const oldResponse = page.waitForResponse(r => new URL(r.url()).pathname === '/api/v1/' + endpointOf(1));
      slow.release({ status: 404 });
      await oldResponse;
      await frames();
      assert.equal(await title.innerText(), 'Newest detail');

      const olderSuccess = hold(1), latestError = hold(1);
      await refresh();
      await waitForGate(olderSuccess);
      await refresh();
      await waitForGate(latestError);
      latestError.release({ status: 404 });
      await panel.getByText(/no longer/).waitFor();
      const response = page.waitForResponse(r => new URL(r.url()).pathname === '/api/v1/' + endpointOf(1));
      olderSuccess.release({ status: 200, name: 'Earlier successful detail' });
      await response;
      await frames();
      assert.equal(await title.count(), 0);
      assert.match(await panel.innerText(), /no longer/);
    });

    await check(resource, 'does not reuse an earlier visit to the same selection', async ({ page, panel, title, select, titled, hold, refresh, frames, endpointOf }) => {
      const oldA = hold(0);
      await refresh();
      await waitForGate(oldA);
      const b = hold(1);
      await select(1);
      await waitForGate(b);
      const newA = hold(0);
      await select(0);
      await waitForGate(newA);
      await panel.locator('.placeholder-loading').waitFor();
      const oldResponse = page.waitForResponse(r => new URL(r.url()).pathname === '/api/v1/' + endpointOf(0));
      oldA.release({ status: 200, name: 'Old visit' });
      await oldResponse;
      await frames();
      assert.equal(await title.count(), 0);
      b.release({ status: 200 });
      newA.release({ status: 200, name: 'New visit' });
      await titled('New visit');
    });

    await check(resource, 'ignores answers after the panel is closed and reopened', async ({ page, panel, title, select, titled, hold, refresh, frames, endpointOf }) => {
      const old = hold(0);
      await refresh();
      await waitForGate(old);
      await page.locator('.split-bottom .detail-close').click();
      await panel.waitFor({ state: 'detached' });
      const reopened = hold(0);
      await select(0);
      await waitForGate(reopened);
      await panel.locator('.placeholder-loading').waitFor();
      const response = page.waitForResponse(r => new URL(r.url()).pathname === '/api/v1/' + endpointOf(0));
      old.release({ status: 200, name: 'Closed panel detail' });
      await response;
      await frames();
      assert.equal(await title.count(), 0);
      reopened.release({ status: 200, name: 'Reopened panel detail' });
      await titled('Reopened panel detail');
    });
  }
  assert.deepEqual(failures, []);
});
