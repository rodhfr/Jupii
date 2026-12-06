// Requires Playwright and a browser with CDP on localhost:19293.
// Serve desktop/web on localhost:19093 before running this check.
const {chromium} = require('playwright');
const assert = require('node:assert/strict');

(async () => {
  const browser = await chromium.connectOverCDP('http://127.0.0.1:19293');
  const context = await browser.newContext({viewport: {width: 390, height: 844}, isMobile: true});
  try {
    const page = await context.newPage();
    const state = {instanceId: 'before-restart', devices: [], queue: [], discovering: false, discoveryReady: true,
      deviceId: '', connected: false, playing: false, busy: false, volume: 0,
      lastDeviceId: '', reconnectStatus: '', subtitles: {}, playbackRequest: {}};
    let searches = 0, connections = 0, reconnects = 0, subtitleChanges = 0;
    await page.route('**/api/**', async route => {
      const request = route.request();
      const url = new URL(request.url());
      if (url.pathname === '/api/state') return route.fulfill({json: state});
      assert.equal(request.method(), 'POST');
      if (url.pathname === '/api/restart') {
        const previous = state.instanceId;
        setTimeout(() => { state.instanceId = 'after-restart'; }, 1500);
        return route.fulfill({status: 202, json: {instanceId: previous}});
      } else if (url.pathname === '/api/discover') {
        searches++;
        state.discovering = true;
      } else if (url.pathname === '/api/device') {
        assert.equal(url.searchParams.get('value'), 'tv');
        connections++;
        state.deviceId = 'tv';
        state.connected = true;
        state.lastDeviceId = 'tv';
      } else if (url.pathname === '/api/reconnect') {
        assert.equal(url.searchParams.get('value'), state.deviceId);
        reconnects++;
        state.reconnectStatus = 'pending';
      } else if (url.pathname === '/api/subtitle') {
        assert.equal(url.searchParams.get('value'), state.subtitles.id);
        assert.equal(url.searchParams.get('track'), '7');
        subtitleChanges++;
        state.subtitles = {...state.subtitles, selection: 7, status: 'applied'};
      } else if (url.pathname === '/api/move-top' || url.pathname === '/api/move-bottom') {
        assert.equal(url.searchParams.get('value'), 'episode');
        const item = state.queue.find(item => item.id === 'episode');
        const others = state.queue.filter(entry => entry !== item);
        state.queue = url.pathname === '/api/move-top' ? [item, ...others] : [...others, item];
      } else if (url.pathname === '/api/play') {
        assert.equal(url.searchParams.get('value'), 'episode');
        state.playbackRequest = {name: 'Episódio', status: 'preparing', progress: 42};
      } else throw new Error('Unexpected request');
      return route.fulfill({json: {ok: true}});
    });
    await page.goto('http://127.0.0.1:19093/#test-key');
    await page.waitForSelector('#controls:not([hidden])');
    await page.locator('#discover').click();
    await page.waitForFunction(() => document.getElementById('discover').disabled);
    assert.match(await page.locator('#deviceStatus').textContent(), /buscando/);
    await page.locator('#device').focus();
    state.discovering = false;
    state.devices = [{id: 'tv', name: '[LG] SMART TV LH570B'}];
    await page.waitForSelector('#device option[value="tv"]', {state: 'attached'});
    assert.match(await page.locator('#deviceStatus').textContent(), /1 dispositivo encontrado/);
    assert.equal(await page.locator('#discover').isDisabled(), false);
    assert.equal(await page.locator('#message').textContent(), '');
    await page.locator('#device').selectOption('tv');
    await page.waitForFunction(() => document.getElementById('connection').textContent === 'Dispositivo conectado');
    assert.equal(connections, 1);
    await page.locator('#reconnect').click();
    await page.waitForFunction(() => document.getElementById('reconnect').disabled);
    assert.equal(reconnects, 1);
    state.reconnectStatus = 'failed';
    await page.waitForFunction(() => document.getElementById('deviceStatus').textContent.includes('indisponível'));
    state.reconnectStatus = '';
    state.subtitles = {id: 'item with spaces', selection: -1, tracks: [
      {index: 5, language: 'por', title: 'Brasil'}, {index: 7, language: 'por', title: 'Brasil'}]};
    await page.waitForSelector('#subtitle option[value="7"]', {state: 'attached'});
    await page.locator('#subtitle').selectOption('7');
    await page.waitForFunction(() => document.getElementById('subtitleStatus').textContent.includes('atualizada'));
    assert.equal(subtitleChanges, 1);
    assert.equal(await page.locator('#subtitle').inputValue(), '7');
    state.queue = [{id: 'episode', name: 'Episódio', active: false}];
    state.queue.unshift({id: 'other', name: 'Outro', active: false});
    const episode = page.locator('#queue li').filter({hasText: 'Episódio'});
    const moveTop = episode.getByRole('button', {name: 'Mover para o topo'});
    const moveBottom = episode.getByRole('button', {name: 'Mover para o fim'});
    await moveBottom.waitFor();
    assert.equal(await moveBottom.isDisabled(), true);
    await moveTop.click();
    await page.waitForFunction(() => document.querySelector('#queue li > button').textContent === 'Episódio');
    assert.equal(await moveTop.isDisabled(), true);
    await moveBottom.click();
    await page.waitForFunction(() => document.querySelector('#queue li > button').textContent === 'Outro');
    await page.locator('#queue').getByRole('button', {name: 'Episódio', exact: true}).click();
    await page.waitForFunction(() => document.getElementById('playbackStatus').textContent.includes('Preparando'));
    assert.equal(await page.locator('#playbackProgress').isVisible(), true);
    assert.equal(await page.locator('#playbackProgress').evaluate(progress => progress.value), 42);
    assert.equal(await page.locator('#message').textContent(), '');
    state.playbackRequest = {
      name: 'Though.I.Am.an.Inept.Villainess.S01E01.Though.I.Am.an.Inept.Villainess.1080p.CR.WEB-DL.DUAL.AAC2.0.H.264-VARYG.mkv',
      status: 'failed', error: 'Falha na TV'
    };
    await page.waitForFunction(() => document.getElementById('playbackStatus').textContent.includes('Falha na TV'));
    assert.equal(await page.locator('#playbackStatus').evaluate(status => status.scrollWidth <= status.clientWidth), true);
    await page.locator('#discover').click();
    await page.waitForFunction(() => document.getElementById('discover').disabled);
    state.discovering = false;
    state.devices = [];
    state.deviceId = '';
    state.connected = false;
    await page.waitForFunction(() => document.getElementById('deviceStatus').textContent.includes('Nenhum dispositivo'));
    assert.equal(await page.locator('#device').inputValue(), '');
    assert.equal(searches, 2);
    assert.equal(await page.evaluate(() => document.documentElement.scrollWidth > innerWidth), false);
    await page.locator('#reconnect').click();
    await page.waitForFunction(() => document.getElementById('reconnect').disabled);
    assert.equal(reconnects, 2);
    page.once('dialog', dialog => dialog.dismiss());
    await page.locator('#restart').click();
    assert.equal(state.instanceId, 'before-restart');
    page.once('dialog', dialog => dialog.accept());
    await page.locator('#restart').click();
    await page.waitForFunction(() => document.getElementById('message').textContent.includes('Aguardando'));
    await page.waitForFunction(() => document.getElementById('message').textContent === 'Jupii reiniciado.');
    assert.equal(await page.locator('#controls').isVisible(), true);
    console.log('Web UI: discovery, reconnect with selected or last device, unavailable status, subtitle selection, and queue controls passed.');
  } finally {
    await context.close();
    await browser.close();
  }
})().catch(error => {console.error(error); process.exit(1);});
