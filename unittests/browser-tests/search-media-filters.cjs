// Run with Node and Playwright installed: node unittests/browser-tests/search-media-filters.cjs
const assert = require('node:assert/strict');
const { serveStatic, launchBrowser, collectPageErrors, run } = require('./lib/harness.cjs');

run(async () => {
  const server = await serveStatic();
  const browser = await launchBrowser();
  const page = await browser.newPage({ locale: 'en-US', viewport: { width: 1400, height: 1000 } });
  page.setDefaultTimeout(10000);
  const errors = collectPageErrors(page);
  const posted = [];
  let unsupported = false;
  let metadataSupported = true;
  let nextId = 10;
  const media = { min_bitrate_kilobits_per_second: null, min_duration_seconds: null,
                  codec: null, title: null, album: null, artist: null };
  await page.route('**/api/v1/**', async route => {
    const request = route.request();
    const endpoint = new URL(request.url()).pathname.replace('/api/v1/', '');
    let body = {};
    switch (endpoint) {
      case 'auth/session': body = { role: 'admin' }; break;
      case 'events': await route.fulfill({ contentType: 'text/event-stream', body: ': connected\n\n' }); return;
      case 'categories': body = { categories: [{ index: 0, name: 'Default' }] }; break;
      case 'status': body = { ec_connected: true, search_metadata_supported: metadataSupported }; break;
      case 'search':
        if (request.method() === 'POST') {
          const sent = request.postDataJSON();
          posted.push(sent);
          const hasMedia = ['min_bitrate_kilobits_per_second', 'min_duration_seconds', 'codec', 'title', 'album', 'artist']
            .some(key => key in sent);
          if (unsupported && hasMedia) {
            await route.fulfill({ status: 503, json: { error: { code: 'ec_unsupported',
              message: 'the connected amuled does not support media search filters' } } });
            return;
          }
          await route.fulfill({ status: 202, json: { search_id: nextId++, query: sent.query, type: sent.type, state: 'running' } });
          return;
        }
        // A search another client started: its row carries the media filters.
        body = { searches: [
          { search_id: 7, query: 'old concert', type: 'kad', state: 'finished', result_count: 0,
            min_bitrate_kilobits_per_second: 256, min_duration_seconds: 600, codec: 'MP3',
            title: 'Opening', album: 'Live', artist: 'Someone' },
          { search_id: 8, query: 'plain', type: 'global', state: 'finished', result_count: 0, ...media },
        ] };
        break;
    }
    if (/^search\/\d+\/results$/.test(endpoint)) body = { results: [] };
    await route.fulfill({ json: body });
  });

  await page.goto(`${server.origin}/#/search`);
  await page.locator('#view .search-form').waitFor();
  const field = name => page.locator(`input[name="${name}"]`);
  const fillMedia = async values => {
    for (const [name, value] of Object.entries(values)) await field(name).fill(value);
  };
  const submit = async () => {
    const before = posted.length;
    await page.getByRole('button', { name: 'Search', exact: true }).click();
    const deadline = Date.now() + 5000;
    while (posted.length === before && Date.now() < deadline) await new Promise(resolve => setTimeout(resolve, 20));
    assert.equal(posted.length, before + 1, 'a search was posted');
    return posted[posted.length - 1];
  };

  const extended = page.getByLabel('Extended parameters');
  assert.equal(await extended.isChecked(), false, 'the extended parameters start closed');
  assert.equal(await field('search_min_bitrate').count(), 0);
  assert.equal(await field('search_extension').count(), 0);
  await field('query').fill('concert');
  assert.deepEqual(await submit(), { query: 'concert', type: 'global' });
  console.log('PASS: the extended parameters start closed and nothing extra is sent');

  await extended.check();
  await fillMedia({
    search_extension: 'flac', search_min_bitrate: '320', search_min_duration: '3723', search_codec: ' FLAC ',
    search_artist: 'Example Artist',
  });
  assert.deepEqual(await submit(), {
    query: 'concert', type: 'global', extension: 'flac', min_bitrate_kilobits_per_second: 320,
    min_duration_seconds: 3723, codec: 'FLAC', artist: 'Example Artist',
  });
  console.log('PASS: only the filters that are set are sent, trimmed, with whole numbers');

  await extended.uncheck();
  assert.deepEqual(await submit(), { query: 'concert', type: 'global' });
  await extended.check();
  assert.equal(await field('search_codec').inputValue(), ' FLAC ', 'closing the group keeps what was typed');
  console.log('PASS: a closed group sends no filter, even one typed before');

  await fillMedia({
    search_extension: '', search_min_bitrate: '', search_min_duration: '', search_codec: '', search_artist: '',
  });
  await extended.uncheck();
  await page.getByRole('button', { name: 'Load search into the form' }).nth(0).waitFor();
  const restoreButtons = page.getByRole('button', { name: 'Load search into the form' });
  const tabs = page.getByRole('tab');
  const restore = async text => {
    const tab = tabs.filter({ hasText: text });
    await tab.first().waitFor();
    await tab.first().locator('xpath=following-sibling::button[contains(@class,"tab-restore")][1]').click();
  };
  await restore('old concert');
  assert.equal(await extended.isChecked(), true, 'loading a search that used filters opens the group');
  assert.equal(await field('search_min_bitrate').inputValue(), '256');
  assert.equal(await field('search_min_duration').inputValue(), '600');
  assert.equal(await field('search_codec').inputValue(), 'MP3');
  assert.equal(await field('search_media_title').inputValue(), 'Opening');
  assert.equal(await field('search_album').inputValue(), 'Live');
  assert.equal(await field('search_artist').inputValue(), 'Someone');
  console.log('PASS: a search row reloads its media filters into the form');

  await restore('plain');
  for (const name of ['search_min_bitrate', 'search_min_duration', 'search_codec', 'search_media_title', 'search_album', 'search_artist'])
    assert.equal(await field(name).inputValue(), '', name);
  console.log('PASS: a row without media filters clears them');
  assert.equal(await extended.isChecked(), true, 'loading a search without filters leaves the group open');
  assert.ok(await restoreButtons.count() > 0);

  unsupported = true;
  await fillMedia({ search_codec: 'FLAC' });
  await submit();
  await page.locator('.toast.error', { hasText: 'does not support media filters' }).waitFor();
  console.log('PASS: a daemon that refuses media filters at submit gets a clear message');

  // A daemon that says up front it has no media filters: the fields are disabled.
  metadataSupported = false;
  unsupported = false;
  await page.reload();
  await page.locator('#view .search-form').waitFor();
  await extended.check();
  for (const name of ['search_min_bitrate', 'search_min_duration', 'search_codec', 'search_media_title', 'search_album', 'search_artist'])
    assert.equal(await field(name).isDisabled(), true, name);
  assert.equal(await field('search_extension').isDisabled(), false, 'the other filters stay usable');
  await page.getByText('The connected daemon does not support media filters. Update the daemon to use these fields.').waitFor();
  await field('query').fill('concert');
  assert.deepEqual(await submit(), { query: 'concert', type: 'global' });
  console.log('PASS: a daemon without media filters gets disabled fields and its own text');

  assert.deepEqual(errors, []);
  await page.close();
});
