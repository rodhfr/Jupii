'use strict';
const el = id => document.getElementById(id);
let token = location.hash.slice(1) || localStorage.getItem('jupii-token') || '';
if (location.hash) {
  localStorage.setItem('jupii-token', token);
  history.replaceState(null, '', location.pathname);
}
let restarting = false;
let state = null, queueKey = '', deviceKey = '', subtitleKey = '', timer;
let volumeQueue = Promise.resolve(), volumePending = 0, volumeTarget = null, volumeHoldUntil = 0;
let seekTarget = null, seekHoldUntil = 0, seekQueue = Promise.resolve();
const time = seconds => {
  seconds = Math.max(0, seconds || 0);
  return `${Math.floor(seconds / 60)}:${String(seconds % 60).padStart(2, '0')}`;
};
async function api(path, method = 'GET') {
  const response = await fetch(`/api/${path}`, {
    method, headers: {Authorization: `Bearer ${token}`}, cache: 'no-store',
    signal: AbortSignal.timeout(8000)
  });
  if (response.status === 401) {
    el('login').hidden = false;
    el('controls').hidden = true;
    el('restart').hidden = true;
    throw new Error('Use a chave do link nas configurações do Jupii.');
  }
  const data = await response.json();
  if (!response.ok) throw new Error(data.error || 'Comando indisponível.');
  return data;
}
function render(data) {
  if (state && state.title !== data.title) seekTarget = null;
  state = data;
  const downloads = data.youtubeQueue || [];
  const progress = el('youtubeProgress');
  const activeDownload = ['pending', 'waiting', 'adding'].includes(data.youtubeStatus);
  progress.hidden = !activeDownload;
  if (activeDownload) {
    if (data.youtubeStatus === 'pending' && data.youtubeProgress >= 0 && data.youtubeProgress < 100) {
      progress.value = data.youtubeProgress;
      el('youtubeStatus').textContent = `Baixando vídeo ou áudio: ${data.youtubeProgress}%`;
    } else {
      progress.removeAttribute('value');
      el('youtubeStatus').textContent = data.youtubeStatus === 'pending' ? 'Preparando vídeo e legendas…' : 'Adicionando à fila…';
    }
  } else el('youtubeStatus').textContent = downloads.length ? 'Aguardando download…' : '';
  const failure = data.youtubeLastFailure || {};
  el('youtubeError').hidden = !failure.error && !(data.youtubeStatus === 'failed' && data.youtubeError);
  el('youtubeError').textContent = failure.error ? `Falha em ${failure.url}: ${failure.error}` : data.youtubeError || '';
  el('youtubeQueue').replaceChildren();
  downloads.forEach((item, index) => {
    const row = document.createElement('li');
    row.textContent = `${index === 0 && activeDownload ? 'Baixando' : 'Aguardando'}: ${item.url}`;
    el('youtubeQueue').append(row);
  });
  el('login').hidden = true;
  el('controls').hidden = false;
  el('restart').hidden = false;
  el('connection').textContent = data.connected ? 'Dispositivo conectado' : 'Escolha um dispositivo';
  el('discover').disabled = data.discovering || !data.discoveryReady;
  el('discover').textContent = data.discovering ? 'Buscando…' : 'Buscar';
  const reconnecting = data.reconnectStatus === 'pending';
  el('device').disabled = reconnecting;
  el('discover').disabled ||= reconnecting;
  el('reconnect').textContent = reconnecting ? 'Reconectando…' : 'Reconectar';
  el('deviceStatus').textContent = reconnecting ? 'Reconectando à TV…' :
    data.reconnectStatus === 'failed' ? 'A TV ficou indisponível. Confira se ela está ligada e na mesma rede.' :
    data.reconnectStatus === 'connected' && data.connected ? 'TV reconectada.' :
    data.discovering ? 'O computador está buscando dispositivos na rede…' :
    !data.discoveryReady ? 'A rede do computador ainda não está pronta para a busca.' :
    data.devices.length ? `${data.devices.length} ${data.devices.length === 1 ? 'dispositivo encontrado. Selecione-o acima para conectar.' : 'dispositivos encontrados. Selecione um acima para conectar.'}` :
    'Nenhum dispositivo UPnP/DLNA encontrado. Verifique se a TV está ligada e na mesma rede do computador.';
  el('title').textContent = data.title || 'Escolha um vídeo na fila';
  const media = data.mediaInfo || {};
  el('mediaDetails').hidden = !media.id;
  el('mediaName').textContent = media.name ? `Informações: ${media.name}` : '';
  el('mediaCodecs').textContent = media.status === 'probing' ? 'Lendo codecs…' :
    media.status === 'ready' ? `Vídeo: ${(media.video || []).join(', ') || 'não identificado'} · Áudio: ${(media.audio || []).join(', ') || 'não identificado'}` :
    'Informações indisponíveis para este item.';
  const playback = data.playbackRequest || {};
  const playbackMessages = {
    requested: 'Solicitando reprodução',
    preparing: 'Preparando vídeo compatível',
    starting: 'Iniciando na TV'
  };
  const playbackStatus = el('playbackStatus');
  playbackStatus.textContent = playback.status === 'failed' ? `${playback.name}: ${playback.error}` :
    playbackMessages[playback.status] ? `${playbackMessages[playback.status]}: ${playback.name}…` : '';
  playbackStatus.hidden = !playbackStatus.textContent;
  const playbackProgress = el('playbackProgress');
  const preparingPlayback = playback.status === 'preparing';
  playbackProgress.hidden = !preparingPlayback;
  if (preparingPlayback && playback.progress >= 0) playbackProgress.value = playback.progress;
  else if (!preparingPlayback) playbackProgress.removeAttribute('value');
  el('playState').textContent = data.busy ? 'Atualizando a fila…' : data.playing ? 'Reproduzindo agora' : 'Reprodução pausada';
  el('play').textContent = data.playing ? 'Pausar' : 'Reproduzir';
  el('play').disabled = !data.connected || data.busy;
  el('stop').disabled = !data.connected;
  el('previous').disabled = !data.connected || !data.prevSupported;
  el('next').disabled = !data.connected || !data.nextSupported;
  el('seek').disabled = el('rewind90').disabled = el('rewind10').disabled = el('forward10').disabled = el('forward90').disabled = !data.connected || !data.seekSupported || data.duration <= 0;
  if (seekTarget !== null && (Math.abs(data.position - seekTarget) <= 2 || Date.now() >= seekHoldUntil)) seekTarget = null;
  if (document.activeElement !== el('seek')) {
    el('seek').max = data.duration || 1;
    el('seek').value = seekTarget === null ? (data.position || 0) : seekTarget;
  }
  el('position').textContent = time(Number(el('seek').value));
  el('duration').textContent = time(data.duration);
  el('volume').disabled = el('mute').disabled = el('volumeDown').disabled = el('volumeUp').disabled = !data.volumeSupported;
  if (!volumePending && (data.volume === volumeTarget || Date.now() >= volumeHoldUntil)) volumeTarget = null;
  if (volumeTarget === null && document.activeElement !== el('volume')) el('volume').value = data.volume;
  el('volumeValue').textContent = `${el('volume').value}%`;
  el('mute').textContent = data.mute ? 'Ativar som' : 'Silenciar';
  el('mute').setAttribute('aria-pressed', String(data.mute));
  const nextDevices = JSON.stringify([data.devices, data.deviceId]);
  if (nextDevices !== deviceKey) {
    deviceKey = nextDevices;
    const selected = el('device').value;
    el('device').replaceChildren(new Option('Selecione um dispositivo', ''));
    for (const device of data.devices) el('device').add(new Option(device.name, device.id));
    el('device').value = data.deviceId || selected;
    if (el('device').selectedIndex < 0) el('device').value = '';
  }
  el('reconnect').disabled = reconnecting || !data.discoveryReady ||
    !(el('device').value || data.lastDeviceId);
  const subtitles = data.subtitles || {};
  el('subtitleControls').hidden = !subtitles.id;
  const nextSubtitles = JSON.stringify([subtitles.id, subtitles.tracks]);
  if (nextSubtitles !== subtitleKey) {
    subtitleKey = nextSubtitles;
    el('subtitle').replaceChildren(new Option('Automático', '-1'), new Option('Sem legenda', '-2'));
    for (const [i, track] of (subtitles.tracks || []).entries()) {
      const label = [track.language, track.title].filter(Boolean).join(' · ');
      el('subtitle').add(new Option(label ? `${i + 1}. ${label}` : `Faixa ${i + 1}`, track.index));
    }
  }
  el('subtitle').disabled = subtitles.status === 'preparing' || reconnecting;
  if (!el('subtitle').disabled) el('subtitle').value = String(subtitles.selection ?? -1);
  el('subtitleStatus').textContent = ({
    preparing: 'Preparando a legenda…',
    applied: 'Legenda atualizada na TV.',
    deferred: 'A escolha será aplicada na próxima reprodução.',
    failed: 'Não foi possível trocar a legenda.',
    canceled: 'Troca de legenda cancelada.'
  })[subtitles.status] || '';
  const nextQueue = JSON.stringify([data.queue, data.connected, data.busy]);
  if (nextQueue !== queueKey) {
    queueKey = nextQueue;
    el('queue').replaceChildren();
    for (const [index, item] of data.queue.entries()) {
      const row = document.createElement('li');
      const button = document.createElement('button');
      button.textContent = item.name || 'Sem título';
      button.disabled = !data.connected || data.busy;
      button.setAttribute('aria-current', String(item.active));
      button.addEventListener('click', () => command('play', item.id));
      row.className = 'queue-item';
      const actions = document.createElement('div');
      actions.className = 'queue-actions';
      for (const [action, label] of [['media', 'Ver codecs'], ['move-top', 'Mover para o topo'], ['move-up', 'Subir na fila'], ['move-down', 'Descer na fila'], ['move-bottom', 'Mover para o fim'], ['remove', 'Tirar da fila'], ['trash', 'Mover para a lixeira']]) {
        if (action === 'trash' && !item.trashable) continue;
        const control = document.createElement('button');
        control.setAttribute('aria-label', label);
        control.title = label;
        const icon = document.createElementNS('http://www.w3.org/2000/svg', 'svg');
        icon.setAttribute('viewBox', '0 0 24 24');
        icon.setAttribute('aria-hidden', 'true');
        const shape = document.createElementNS(icon.namespaceURI, 'path');
        shape.setAttribute('d', action === 'media' ? 'M12 11v6m0-10v.1M21 12a9 9 0 1 1-18 0 9 9 0 0 1 18 0Z' : action === 'move-top' ? 'M5 4h14M12 21V8m-6 6 6-6 6 6' :
          action === 'move-bottom' ? 'M5 20h14M12 3v13m-6-6 6 6 6-6' : action === 'move-up' ? 'M12 19V5m-6 6 6-6 6 6' :
          action === 'move-down' ? 'M12 5v14m-6-6 6 6 6-6' : action === 'trash'
          ? 'M4 7h16m-13 0 1 13h8l1-13M9 7V4h6v3m-5 3v7m4-7v7'
          : 'M4 6h16M4 12h16M4 18h6m5 0h5');
        icon.append(shape);
        control.append(icon);
        control.disabled = data.busy || ((action === 'move-up' || action === 'move-top') && index === 0) ||
          ((action === 'move-down' || action === 'move-bottom') && index === data.queue.length - 1);
        control.addEventListener('click', () => {
          if (action === 'trash' && !window.confirm(`Mover “${item.name}” para a lixeira e tirar da fila?`)) return;
          command(action, item.id);
        });
        actions.append(control);
      }
      row.append(button, actions);
      el('queue').append(row);
    }
  }
  el('empty').hidden = data.queue.length > 0;
  el('rescanVideoFolder').disabled = !data.canRescanVideoFolder;
  el('sortQueue').disabled = data.busy || data.queue.length < 2;
  el('count').textContent = `${data.queue.length} ${data.queue.length === 1 ? 'item' : 'itens'}`;
}
async function refresh() {
  clearTimeout(timer);
  if (restarting) return;
  if (!token) {
    el('login').hidden = false;
    el('connection').textContent = 'Aguardando chave';
    return;
  }
  try {
    const data = await api('state');
    if (restarting) return;
    render(data);
  } catch (error) {
    if (restarting) return;
    el('connection').textContent = 'Sem conexão';
    el('message').textContent = `${error.message} Confira se o Jupii está aberto e se ambos estão na mesma rede.`;
  }
  timer = setTimeout(refresh, 2000);
}
async function command(action, value) {
  try {
    await api(action + (value === undefined ? '' : `?value=${encodeURIComponent(value)}`), 'POST');
    el('message').textContent = action === 'discover' || (action === 'play' && value) ? '' : 'Comando enviado.';
    await refresh();
  } catch (error) {
    el('message').textContent = error.message;
  }
}
el('restart').addEventListener('click', async () => {
  if (!window.confirm('Reiniciar o Jupii? A reprodução será interrompida.')) return;
  restarting = el('restart').disabled = true;
  try {
    const previous = await api('restart', 'POST');
    el('controls').hidden = true;
    el('connection').textContent = 'Reiniciando…';
    el('message').textContent = 'Aguardando o Jupii voltar…';
    const deadline = Date.now() + 45000;
    while (Date.now() < deadline) {
      await new Promise(resolve => setTimeout(resolve, 1000));
      const data = await api('state').catch(() => null);
      if (data?.instanceId && data.instanceId !== previous.instanceId) {
        render(data);
        el('message').textContent = 'Jupii reiniciado.';
        return;
      }
    }
    el('message').textContent = 'O Jupii não voltou a responder após o reinício.';
  } catch (error) {
    el('message').textContent = error.message;
  } finally {
    restarting = el('restart').disabled = false;
    timer = setTimeout(refresh, 2000);
  }
});
el('login').addEventListener('submit', event => {
  event.preventDefault();
  token = el('token').value.trim();
  localStorage.setItem('jupii-token', token);
  refresh();
});
window.addEventListener('hashchange', () => {
  if (!location.hash) return;
  token = location.hash.slice(1);
  localStorage.setItem('jupii-token', token);
  history.replaceState(null, '', location.pathname);
  refresh();
});
el('device').addEventListener('change', () => { if (el('device').value) command('device', el('device').value); });
el('discover').addEventListener('click', () => command('discover'));
el('reconnect').addEventListener('click', () => command('reconnect', el('device').value));
el('subtitle').addEventListener('change', async () => {
  const id = state?.subtitles?.id;
  if (!id) return;
  const selector = el('subtitle');
  selector.disabled = true;
  try {
    await api(`subtitle?value=${encodeURIComponent(id)}&track=${encodeURIComponent(selector.value)}`, 'POST');
    await refresh();
  } catch (error) {
    el('message').textContent = error.message;
    await refresh();
  }
});
el('rescanVideoFolder').addEventListener('click', () => command('rescan-video-folder'));
el('sortQueue').addEventListener('click', () => command('sort'));
el('play').addEventListener('click', () => command(state && state.playing ? 'pause' : 'play'));
for (const action of ['previous', 'next', 'stop']) el(action).addEventListener('click', () => command(action));
el('mute').addEventListener('click', () => command('mute', String(!state.mute)));
el('volume').addEventListener('input', () => { el('volumeValue').textContent = `${el('volume').value}%`; });
function setVolume(value) {
  volumeTarget = Number(value);
  volumeHoldUntil = Date.now() + 3000;
  el('volume').value = value;
  el('volumeValue').textContent = `${el('volume').value}%`;
  volumePending++;
  volumeQueue = volumeQueue.then(() => api(`volume?value=${value}`, 'POST')).catch(error => {
    el('message').textContent = error.message;
  }).finally(() => {
    if (--volumePending === 0) refresh();
  });
}
el('volume').addEventListener('change', () => setVolume(el('volume').value));
for (const [id, step] of [['volumeDown', -1], ['volumeUp', 1]]) {
  el(id).addEventListener('click', () => {
    const value = Math.max(0, Math.min(100, Number(el('volume').value) + step));
    if (value !== Number(el('volume').value)) setVolume(value);
  });
}
el('seek').addEventListener('input', () => { el('position').textContent = time(Number(el('seek').value)); });
function seekTo(value) {
  seekTarget = Math.max(0, Math.min(state.duration, value));
  seekHoldUntil = Date.now() + 4000;
  el('seek').value = seekTarget;
  el('position').textContent = time(seekTarget);
  const target = seekTarget;
  seekQueue = seekQueue.then(() => command('seek', target));
}
el('seek').addEventListener('change', () => seekTo(Number(el('seek').value)));
el('rewind90').addEventListener('click', () => seekTo(Number(el('seek').value) - 90));
el('rewind10').addEventListener('click', () => seekTo(Number(el('seek').value) - 10));
el('forward10').addEventListener('click', () => seekTo(Number(el('seek').value) + 10));
el('forward90').addEventListener('click', () => seekTo(Number(el('seek').value) + 90));
el('upload').addEventListener('submit', async event => {
  event.preventDefault();
  const input = el('videoFile');
  const file = input.files[0];
  if (!file) return;
  el('uploadButton').disabled = input.disabled = true;
  el('uploadStatus').textContent = 'Enviando vídeo…';
  try {
    const response = await fetch('/api/upload?value=' + encodeURIComponent(file.name), {
      method: 'POST', headers: {Authorization: `Bearer ${token}`}, body: file
    });
    const result = await response.json();
    if (!response.ok) throw new Error(result.error || 'Falha no envio.');
    input.value = '';
    el('uploadStatus').textContent = `“${result.filename || file.name}” foi salvo e aparecerá na fila em instantes.`;
    await refresh();
  } catch (error) {
    el('uploadStatus').textContent = error.message;
  } finally {
    el('uploadButton').disabled = input.disabled = false;
  }
});
el('youtube').addEventListener('submit', async event => {
  event.preventDefault();
  const input = el('youtubeLink');
  el('youtubeButton').disabled = input.disabled = true;
  const status = el('youtubeSubmitStatus');
  status.textContent = 'Adicionando link…';
  try {
    await api('youtube?value=' + encodeURIComponent(input.value.trim()), 'POST');
    input.value = '';
    status.textContent = '';
    await refresh();
  } catch (error) {
    status.textContent = error.message;
  } finally {
    el('youtubeButton').disabled = input.disabled = false;
  }
});
refresh();
