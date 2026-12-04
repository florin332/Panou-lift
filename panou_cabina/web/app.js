const $ = id => document.getElementById(id);
const text = (id, value) => { $(id).textContent = value; };
const resetReasonText = reason => ({
  1: 'POR / Brownout',
  2: 'Reset watchdog',
  3: 'Repornire software / pin RUN',
  4: 'Reset prin 4 apasari'
}[reason] || 'Cauza necunoscuta (' + reason + ')');

const themeToggle = $('theme-toggle');
const homePage = $('home-page');
const soundSettingsPage = $('sound-settings-page');
const soundMgmtPage = $('sound-mgmt-page');
const settingsNav = $('settings-nav');
const homeNav = $('home-nav');
const pageTitle = $('page-title');
const savedTheme = localStorage.getItem('webTheme');
const initialTheme = savedTheme === 'light' ? 'light' : 'dark';
document.documentElement.dataset.theme = initialTheme;
themeToggle.checked = initialTheme === 'dark';
themeToggle.addEventListener('change', () => {
  const theme = themeToggle.checked ? 'dark' : 'light';
  document.documentElement.dataset.theme = theme;
  localStorage.setItem('webTheme', theme);
});

function showPage(page) {
  homePage.hidden = page !== 'home';
  soundSettingsPage.hidden = page !== 'settings';
  soundMgmtPage.hidden = page !== 'sounds';
  settingsNav.hidden = page !== 'home';
  homeNav.hidden = page !== 'settings';
  pageTitle.textContent = page === 'settings' ? 'Setari sunet'
    : page === 'sounds' ? 'Gestionare sunete'
    : 'Stare lift';
}

settingsNav.addEventListener('click', () => showPage('settings'));
homeNav.addEventListener('click', () => showPage('home'));

let webAuthorization = '';
let webAuthenticated = false;
let networkFormDirty = false;
let audioGainDirty = false;
let serviceModeActive = false;
let audioUploadBusy = false;
const commandToggles = {
  'display-test-toggle': {
    startCommand: 'mb_32 1', stopCommand: 'mb_33',
    startLabel: 'Test display', stopLabel: 'Oprire test display'
  },
  'counter-display-toggle': {
    startCommand: 'mb_61 1', stopCommand: 'mb_62 1',
    startLabel: 'Afiseaza contoare', stopLabel: 'Ascunde contoare'
  }
};

const otaPhaseNames = ['Pregatit', 'Upload in curs...', 'Incarcat pe SD',
  'Verificare in curs...', 'Verificat', 'Instalare ceruta...',
  'Oprire servicii...', 'Instalare in curs...', 'Eroare', 'Finalizat'];
let lastOtaState = null;

function updateOtaUi(s) {
  const section = $('ota-section');
  section.hidden = !webAuthenticated;
  if (!webAuthenticated) return;
  if (s.update) lastOtaState = s.update;
  const u = lastOtaState;
  if (!u) return;
  $('ota-file').disabled = !serviceModeActive;
  const hasFile = $('ota-file').files.length > 0;
  $('ota-upload').disabled = !serviceModeActive || !hasFile ||
    !(u.phase === 0 || u.phase === 2 || u.phase === 4 || u.phase === 8 || u.phase === 9);
  $('ota-verify').disabled = !serviceModeActive || u.phase !== 2;
  $('ota-apply').disabled = !serviceModeActive || u.phase !== 4 || (u.compatKnown && !u.compat);
  let status = serviceModeActive
    ? 'Stare: ' + (otaPhaseNames[u.phase] || ('Necunoscuta (' + u.phase + ')'))
    : 'Disponibil numai in Service Mode (apasa Intrare service).';
  if (u.file) status += ' | ' + u.file;
  if (u.compatKnown) status += u.compat ? ' | compatibil' : ' | INCOMPATIBIL cu acest panou';
  if (serviceModeActive && u.bootOk) status += ' | boot confirmat';
  if (serviceModeActive && u.error) status += ' | ' + u.error;
  $('ota-status').textContent = status;
  if (u.total > 0 && (u.phase === 1 || u.phase === 3)) {
    $('ota-progress').style.width = Math.floor(u.bytes * 100 / u.total) + '%';
  } else if (u.phase === 0) {
    $('ota-progress').style.width = '0';
  }
}

function updateAudioUi() {
  $('audio-section').hidden = !webAuthenticated;
  $('audio-file').disabled = !webAuthenticated || !serviceModeActive || audioUploadBusy;
  $('audio-upload').disabled = !webAuthenticated || !serviceModeActive || audioUploadBusy ||
    !$('audio-file').files.length;
  updateSlotPlayButtons();
}

// Redare directa a sloturilor LittleFS (mb_84), disponibila dupa autentificare.
const slotPlayGrid = $('slot-play-grid');
for (let slot = 1; slot <= 10; slot++) {
  const id = String(slot).padStart(2, '0');
  const button = document.createElement('button');
  button.type = 'button';
  button.textContent = 'Slot ' + id;
  button.onclick = () => command('/api/service', 'mb_84 ' + id);
  slotPlayGrid.appendChild(button);
}

function updateSlotPlayButtons() {
  slotPlayGrid.querySelectorAll('button').forEach(b => { b.disabled = !webAuthenticated; });
  $('sound-mgmt-nav').disabled = !webAuthenticated;
}

// Intrarea in pagina de gestionare: intai ingheata display-ul panoului
// ("UPDATE SOUNDS"), apoi avanseaza. Back dezgheata si revine.
$('sound-mgmt-nav').onclick = async () => {
  if (!webAuthenticated) return;
  try {
    const r = await fetch('/api/audio/display', {
      method: 'POST',
      headers: { 'Content-Type': 'text/plain', 'Authorization': webAuthorization },
      body: 'HOLD'
    });
    if (!r.ok) {
      text('result', 'Eroare ' + r.status + ': ' + (await r.text()));
      return;
    }
    showPage('sounds');
    loadSlots();
    loadSdList();
  } catch (e) {
    text('result', 'Eroare de conexiune');
  }
};

function formatSize(bytes) {
  if (bytes >= 1024 * 1024) return (bytes / 1024 / 1024).toFixed(2) + ' MiB';
  if (bytes >= 1024) return (bytes / 1024).toFixed(1) + ' KiB';
  return bytes + ' B';
}

async function loadSdList() {
  const status = $('sd-list-status');
  const body = $('sd-list-body');
  $('sd-list-refresh').disabled = true;
  status.textContent = 'Se citeste cardul SD...';
  try {
    const r = await fetch('/api/audio/sdlist', {
      method: 'POST',
      headers: { 'Content-Type': 'text/plain', 'Authorization': webAuthorization },
      body: 'LIST'
    });
    if (!r.ok) {
      status.textContent = 'Eroare ' + r.status + ': ' + (await r.text());
      return;
    }
    const data = await r.json();
    const files = data.files.slice().sort((a, b) =>
      (a.dir - b.dir) || ((a.id || 99) - (b.id || 99)) || a.name.localeCompare(b.name));
    body.replaceChildren(...files.map(f => {
      const row = document.createElement('tr');
      [f.dir ? '' : (f.id ? String(f.id).padStart(2, '0') : '-'),
       f.dir ? f.name + '/' : f.name,
       f.dir ? 'director' : formatSize(f.size)].forEach(value => {
        const cell = document.createElement('td');
        cell.textContent = value;
        row.appendChild(cell);
      });
      const playCell = document.createElement('td');
      if (!f.dir && f.id) {
        const play = document.createElement('button');
        play.type = 'button';
        play.textContent = 'Reda';
        play.onclick = () => playSdFile(f.id);
        playCell.appendChild(play);
      }
      row.appendChild(playCell);
      const slotCell = document.createElement('td');
      if (!f.dir && f.id) {
        const select = document.createElement('select');
        for (let slot = 1; slot <= 10; slot++) {
          const option = document.createElement('option');
          option.value = option.textContent = String(slot).padStart(2, '0');
          select.appendChild(option);
        }
        const load = document.createElement('button');
        load.type = 'button';
        load.textContent = 'Incarca';
        load.onclick = () => loadToSlot(select.value, f.name);
        slotCell.append(select, load);
      }
      row.appendChild(slotCell);
      return row;
    }));
    status.textContent = files.length + ' intrari' +
      (data.truncated ? ' (lista trunchiata)' : '');
  } catch (e) {
    status.textContent = 'Eroare de conexiune';
  } finally {
    $('sd-list-refresh').disabled = false;
  }
}

$('sd-list-refresh').onclick = () => { loadSlots(); loadSdList(); };

async function audioPost(path, body) {
  const r = await fetch(path, {
    method: 'POST',
    headers: { 'Content-Type': 'text/plain', 'Authorization': webAuthorization },
    body
  });
  return { ok: r.ok, status: r.status, text: await r.text() };
}

async function loadSlots() {
  const status = $('slot-list-status');
  status.textContent = 'Se citeste starea sloturilor...';
  try {
    const r = await fetch('/api/audio/slots', {
      method: 'POST',
      headers: { 'Content-Type': 'text/plain', 'Authorization': webAuthorization },
      body: 'LIST'
    });
    if (!r.ok) {
      status.textContent = 'Eroare ' + r.status + ': ' + (await r.text());
      return;
    }
    const data = await r.json();
    const events = { stop: 'Oprire', alarm: 'Alarma', overload: 'Suprasarcina' };
    let faults = 0;
    $('slot-list-body').replaceChildren(...data.slots.map(s => {
      const id = String(s.id).padStart(2, '0');
      const mapped = Object.keys(events).filter(k => data.mapped[k] === s.id).map(k => events[k]);
      const sdNote = s.sd === 'valid' ? ' (redare de pe SD)' : (s.sd === 'invalid' ? ' (sursa SD invalida)' : '');
      const state = s.valid ? 'Valid' : (s.source ? 'Corupt' + sdNote : 'Gol');
      if (!s.valid && mapped.length) faults++;
      const row = document.createElement('tr');
      if (!s.valid && mapped.length) row.className = 'slot-fault';
      [id, state, s.source ? s.source + ' (' + s.crc + ')' : '-', mapped.join(', ') || '-'].forEach(value => {
        const cell = document.createElement('td');
        cell.textContent = value;
        row.appendChild(cell);
      });
      const actionCell = document.createElement('td');
      if (s.valid || s.source) {
        const clear = document.createElement('button');
        clear.type = 'button';
        clear.textContent = 'Goleste';
        clear.onclick = () => clearSlot(id);
        actionCell.appendChild(clear);
      }
      row.appendChild(actionCell);
      return row;
    }));
    status.textContent = faults
      ? faults + ' slot(uri) mapate pe evenimente sunt invalide; se foloseste sunetul de avarie'
      : 'Toate sloturile mapate pe evenimente sunt valide';
  } catch (e) {
    status.textContent = 'Eroare de conexiune';
  }
}

async function loadToSlot(slot, name) {
  if (!window.confirm('Se copiaza ' + name + ' in slotul ' + slot + '. Continutul actual al slotului se pierde. Continuati?')) return;
  const status = $('slot-list-status');
  status.textContent = 'Copiere ' + name + ' in slotul ' + slot + '...';
  try {
    const r = await audioPost('/api/audio/toslot', slot + ' ' + name);
    await loadSlots();
    status.textContent = r.ok ? 'Slot ' + slot + ': ' + r.text : 'Eroare ' + r.status + ': ' + r.text;
  } catch (e) {
    status.textContent = 'Eroare de conexiune';
  }
}

async function clearSlot(slot) {
  if (!window.confirm('Se goleste slotul ' + slot + '. Continuati?')) return;
  const status = $('slot-list-status');
  try {
    const r = await audioPost('/api/audio/clearslot', slot);
    await loadSlots();
    status.textContent = r.ok ? 'Slot ' + slot + ': ' + r.text : 'Eroare ' + r.status + ': ' + r.text;
  } catch (e) {
    status.textContent = 'Eroare de conexiune';
  }
}

async function playSdFile(id) {
  const slot = String(id).padStart(2, '0');
  try {
    const r = await fetch('/api/audio/sdplay', {
      method: 'POST',
      headers: { 'Content-Type': 'text/plain', 'Authorization': webAuthorization },
      body: slot
    });
    $('sd-list-status').textContent = r.ok
      ? 'Redare ceruta: ID ' + slot
      : 'Eroare ' + r.status + ': ' + (await r.text());
  } catch (e) {
    $('sd-list-status').textContent = 'Eroare de conexiune';
  }
}

$('sound-mgmt-back').onclick = async () => {
  try {
    await fetch('/api/audio/display', {
      method: 'POST',
      headers: { 'Content-Type': 'text/plain', 'Authorization': webAuthorization },
      body: 'RELEASE'
    });
  } catch (e) { /* revine oricum la pagina principala */ }
  showPage('home');
};

function validateWav(buffer) {
  const view = new DataView(buffer);
  const ascii = (offset, value) => {
    for (let index = 0; index < value.length; index++) {
      if (view.getUint8(offset + index) !== value.charCodeAt(index)) return false;
    }
    return true;
  };
  if (view.byteLength < 12 || !ascii(0, 'RIFF') || !ascii(8, 'WAVE')) {
    throw new Error('Antetul RIFF/WAVE nu este valid');
  }
  const riffEnd = 8 + view.getUint32(4, true);
  if (riffEnd < 12 || riffEnd > view.byteLength) throw new Error('Dimensiunea RIFF nu este valida');

  let validFormat = false;
  let foundData = false;
  let offset = 12;
  while (offset <= riffEnd - 8) {
    const chunkSize = view.getUint32(offset + 4, true);
    const dataOffset = offset + 8;
    if (chunkSize > riffEnd - dataOffset) throw new Error('Chunk WAV trunchiat');
    if (ascii(offset, 'fmt ')) {
      if (chunkSize < 16) throw new Error('Chunk fmt invalid');
      validFormat = view.getUint16(dataOffset, true) === 1 &&
        view.getUint16(dataOffset + 2, true) === 1 &&
        view.getUint32(dataOffset + 4, true) === 16000 &&
        view.getUint32(dataOffset + 8, true) === 32000 &&
        view.getUint16(dataOffset + 12, true) === 2 &&
        view.getUint16(dataOffset + 14, true) === 16;
    } else if (ascii(offset, 'data')) {
      if (foundData || chunkSize === 0 || (chunkSize & 1)) throw new Error('Chunk data invalid');
      foundData = true;
    }
    const paddedSize = chunkSize + (chunkSize & 1);
    if (paddedSize > riffEnd - dataOffset) throw new Error('Chunk WAV trunchiat');
    offset = dataOffset + paddedSize;
  }
  if (!validFormat || !foundData) throw new Error('Formatul cerut este PCM mono 16 kHz/16-bit');
}

function crc32(bytes) {
  let crc = 0xffffffff;
  for (let index = 0; index < bytes.length; index++) {
    crc ^= bytes[index];
    for (let bit = 0; bit < 8; bit++) {
      crc = (crc >>> 1) ^ ((crc & 1) ? 0xedb88320 : 0);
    }
  }
  return (crc ^ 0xffffffff) >>> 0;
}

async function refresh() {
  try {
    const r = await fetch('/api/state', { cache: 'no-store' });
    const s = await r.json();

    text('floor', s.lift.floor);
    text('destination', s.lift.destination);
    text('direction', s.lift.direction);
    text('service', s.lift.service);
    text('occupancy', s.lift.occupied ? 'Ocupat' : 'Liber');

    text('uptime', Math.floor(s.system.uptime / 3600) + ' h ' + Math.floor(s.system.uptime % 3600 / 60) + ' min');
    text('reset', resetReasonText(s.system.resetReason));

    text('frames', s.diagnostics.frames);
    const counting = Boolean(s.diagnostics.counting);
    text('counting', counting ? 'Activ' : 'Oprit');
    const countingToggle = $('counting-toggle');
    countingToggle.dataset.command = counting ? 'mb_64 1' : 'mb_63 1';
    countingToggle.textContent = counting ? 'Opreste numararea' : 'Porneste numararea';
    text('valid', s.diagnostics.valid);
    text('crc', s.diagnostics.crc);
    text('timeouts', s.diagnostics.timeouts);
    text('errors', s.diagnostics.format + s.diagnostics.data);

    text('network', s.network.ip + ' / ' + s.network.mac);
    text('network-detail', (s.network.dhcp ? 'DHCP' : 'Static') + '; IP activ ' + s.network.ip);

    if (!networkFormDirty) {
      const n = $('network-settings').elements;
      n.dhcp.checked = s.network.dhcp;
      n.ip.value = s.network.staticIp;
      n.subnet.value = s.network.subnet;
      n.gateway.value = s.network.gateway;
      n.dns.value = s.network.dns;
    }
    $('settings').elements.lift.value = s.config.lift;
    if (!audioGainDirty) {
      $('audio-gain').value = s.config.gain;
      $('gain-value').textContent = Number(s.config.gain).toFixed(2);
    }
    serviceModeActive = Boolean(s.config.serviceMode);
    const serviceToggle = $('service-toggle');
    serviceToggle.textContent = serviceModeActive ? 'Iesire service' : 'Intrare service';
    serviceToggle.dataset.command = serviceModeActive ? 'SRV EXIT' : 'SRV ENTER';
    if (!serviceModeActive) {
      Object.entries(commandToggles).forEach(([id, toggle]) => {
        const button = $(id);
        button.dataset.command = toggle.startCommand;
        button.textContent = toggle.startLabel;
      });
    }
    updateOtaUi(s);
    updateAudioUi();

    text('auth-note', !s.config.auth
      ? 'Comenzile sunt dezactivate: parola WEB_UI_PASSWORD nu este configurata.'
      : webAuthenticated ? 'Autentificare reusita' : 'Introdu parola pentru a activa comenzile.');
    document.querySelectorAll('[data-command],#save-lift,#save-gain,#save-network')
      .forEach(c => {
        c.disabled = !s.config.auth || !webAuthenticated ||
          (c.hasAttribute('data-service-required') && !serviceModeActive);
      });
    $('web-login-button').disabled = !s.config.auth;
    $('web-logout-button').disabled = !webAuthenticated;
  } catch (e) {
    serviceModeActive = false;
    $('ota-section').hidden = true;
    $('audio-section').hidden = true;
    text('network', 'Conexiune indisponibila');
  }
}

async function authenticate() {
  webAuthorization = 'Basic ' + btoa('service:' + $('web-password').value);
  $('web-password').value = '';
  try {
    const r = await fetch('/api/auth', {
      method: 'POST',
      headers: { 'Content-Type': 'text/plain', 'Authorization': webAuthorization },
      body: 'AUTH'
    });
    webAuthenticated = r.ok;
    const body = await r.text();
    text('result', r.ok ? 'Autentificare reusita' : 'Eroare ' + r.status + ': ' + body);
    if (!r.ok) webAuthorization = '';
    await refresh();
  } catch (e) {
    webAuthorization = '';
    webAuthenticated = false;
    text('result', 'Eroare de conexiune');
  }
}

async function command(path, value, onSuccess) {
  const headers = { 'Content-Type': 'text/plain' };
  if (webAuthorization) headers.Authorization = webAuthorization;
  const r = await fetch(path, { method: 'POST', headers, body: value });
  const body = await r.text();
  if (r.status === 401) {
    webAuthorization = '';
    webAuthenticated = false;
    await refresh();
  }
  text('result', r.ok ? body : 'Eroare ' + r.status + ': ' + body);
  if (r.ok && onSuccess) onSuccess();
  setTimeout(refresh, 250);
}

$('web-login-button').onclick = authenticate;
$('network-settings').addEventListener('input', () => { networkFormDirty = true; });
$('network-settings').addEventListener('change', () => { networkFormDirty = true; });
$('audio-gain').addEventListener('input', event => {
  audioGainDirty = true;
  $('gain-value').textContent = Number(event.currentTarget.value).toFixed(2);
});
$('web-logout-button').onclick = () => {
  webAuthorization = '';
  webAuthenticated = false;
  text('result', 'Deconectat');
  refresh();
};
document.querySelectorAll('[data-command]')
  .forEach(b => {
    b.onclick = () => {
      const toggle = commandToggles[b.id];
      const starts = toggle && b.dataset.command === toggle.startCommand;
      command('/api/service', b.dataset.command, () => {
        if (!toggle) return;
        b.dataset.command = starts ? toggle.stopCommand : toggle.startCommand;
        b.textContent = starts ? toggle.stopLabel : toggle.startLabel;
      });
    };
  });

$('ota-file').onchange = () => updateOtaUi({});
$('audio-file').onchange = updateAudioUi;
$('audio-upload').onclick = async () => {
  const file = $('audio-file').files[0];
  if (!file || !webAuthenticated || !serviceModeActive || audioUploadBusy) return;
  const namePattern = /^(0[1-9]|[12][0-9]|3[01])_[a-z0-9_-]+\.wav$/;
  if (file.name.length > 31 || !namePattern.test(file.name)) {
    $('audio-status').textContent = 'Nume permis: NN_nume.wav, ID 01-31, litere mici';
    return;
  }
  if (file.size < 44 || file.size > 1024 * 1024) {
    $('audio-status').textContent = 'Dimensiunea trebuie sa fie intre 44 B si 1 MiB';
    return;
  }

  audioUploadBusy = true;
  updateAudioUi();
  $('audio-status').textContent = 'Se verifica WAV-ul si se calculeaza CRC32...';
  try {
    const bytes = new Uint8Array(await file.arrayBuffer());
    validateWav(bytes.buffer);
    const expectedCrc = crc32(bytes).toString(16).padStart(8, '0');
    if (!window.confirm('Se va incarca ' + file.name + ' pe cardul SD. Sunetul va fi inhibat temporar. Continuati?')) {
      audioUploadBusy = false;
      updateAudioUi();
      return;
    }

    const xhr = new XMLHttpRequest();
    xhr.open('POST', '/api/audio/upload');
    xhr.setRequestHeader('Authorization', webAuthorization);
    xhr.setRequestHeader('Content-Type', 'application/octet-stream');
    xhr.setRequestHeader('X-Filename', file.name);
    xhr.setRequestHeader('X-Audio-CRC32', expectedCrc);
    xhr.upload.onprogress = event => {
      if (event.lengthComputable) {
        $('audio-progress').style.width = Math.floor(event.loaded * 100 / event.total) + '%';
      }
    };
    xhr.upload.onload = () => {
      $('audio-status').textContent = 'Upload receptionat. Validare pe SD in curs...';
    };
    xhr.onload = () => {
      $('audio-status').textContent = xhr.status === 200
        ? xhr.responseText
        : 'Eroare ' + xhr.status + ': ' + xhr.responseText;
      audioUploadBusy = false;
      updateAudioUi();
    };
    xhr.onerror = () => {
      $('audio-status').textContent = 'Eroare de conexiune la upload';
      audioUploadBusy = false;
      updateAudioUi();
    };
    $('audio-progress').style.width = '0';
    $('audio-status').textContent = 'Upload in curs...';
    xhr.send(file);
  } catch (error) {
    $('audio-status').textContent = error.message || 'WAV invalid';
    audioUploadBusy = false;
    updateAudioUi();
  }
};
$('ota-upload').onclick = () => {
  const file = $('ota-file').files[0];
  if (!file || !webAuthenticated || !serviceModeActive) return;
  if (!file.name.toLowerCase().endsWith('.uf2')) {
    $('ota-status').textContent = 'Selectati un fisier .uf2';
    return;
  }
  if (!window.confirm('Se incarca "' + file.name + '" pe cardul SD al panoului. Continuati?')) return;
  const xhr = new XMLHttpRequest();
  xhr.open('POST', '/api/update/upload');
  xhr.setRequestHeader('Authorization', webAuthorization);
  xhr.setRequestHeader('Content-Type', 'application/octet-stream');
  xhr.setRequestHeader('X-Filename', file.name);
  xhr.upload.onprogress = e => {
    if (e.lengthComputable) {
      $('ota-progress').style.width = Math.floor(e.loaded * 100 / e.total) + '%';
    }
  };
  xhr.onload = () => { $('ota-status').textContent = xhr.responseText; setTimeout(refresh, 300); };
  xhr.onerror = () => { $('ota-status').textContent = 'Eroare de conexiune la upload'; refresh(); };
  $('ota-status').textContent = 'Upload in curs...';
  xhr.send(file);
};
$('ota-verify').onclick = () => command('/api/update/verify', 'VERIFY');
$('ota-apply').onclick = () => {
  if (!window.confirm('Firmware-ul verificat va fi instalat si panoul va reporni. Nu intrerupeti alimentarea. Continuati?')) return;
  command('/api/update/apply', 'APPLY');
};
$('save-lift').onclick = () => command('/api/service', 'mb_11 ' + $('settings').elements.lift.value);
$('save-gain').onclick = () => command('/api/service', 'mb_12 ' + $('audio-gain').value, () => {
  audioGainDirty = false;
});
$('save-network').onclick = () => {
  const f = $('network-settings').elements;
  const body = f.dhcp.checked
    ? 'DHCP'
    : 'STATIC ' + f.ip.value + ' ' + f.subnet.value + ' ' + f.gateway.value + ' ' + f.dns.value;
  command('/api/network', body, () => {
    networkFormDirty = false;
    refresh();
  });
};

refresh();
setInterval(refresh, 2000);
