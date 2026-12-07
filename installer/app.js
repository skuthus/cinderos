// CinderOS Web Installer — Streamlined Guided Download State Machine
// Works on Linux, macOS, and Windows in any modern browser.
// Delivers single-file OTA .bin packages tailored to each Kindle model with client-side SHA-256 checksum checks.

async function sha256Hex(buffer) {
  const hashBuf = await crypto.subtle.digest('SHA-256', buffer);
  const bytes = new Uint8Array(hashBuf);
  let hex = '';
  for (let i = 0; i < bytes.length; i++) {
    hex += bytes[i].toString(16).padStart(2, '0');
  }
  return hex;
}

function formatBytes(bytes) {
  if (bytes < 1024) return `${bytes} B`;
  if (bytes < 1024 * 1024) return `${(bytes / 1024).toFixed(1)} KB`;
  return `${(bytes / (1024 * 1024)).toFixed(2)} MB`;
}

const state = {
  step: 1,
  config: null,
  manifest: null,
  selectedDeviceId: null,
  jailbreakStatus: 'stock', // 'stock' | 'jailbroken'
  k3FwBranch: '3.2.1+',     // '3.2.1+' | '3.0-3.2'
  mode: 'install',          // 'install' | 'uninstall'
  returningFromStage1: false,
  lastStage1DeviceId: null,
  lastBlobUrl: null,
  busy: false,
};

const $ = (id) => document.getElementById(id);

function escapeHtml(str) {
  return String(str)
    .replace(/&/g, '&amp;')
    .replace(/</g, '&lt;')
    .replace(/>/g, '&gt;')
    .replace(/"/g, '&quot;');
}

function setStep(stepNum) {
  state.step = stepNum;
  $('panel-safety').classList.toggle('hidden', stepNum !== 1);
  $('panel-configure').classList.toggle('hidden', stepNum !== 2);
  $('panel-finish').classList.toggle('hidden', stepNum !== 3);

  document.querySelectorAll('.step-item').forEach((el) => {
    const n = parseInt(el.dataset.step, 10);
    el.classList.remove('active', 'done');
    if (n < stepNum) el.classList.add('done');
    else if (n === stepNum) el.classList.add('active');
  });
}

function appendLog(line) {
  const pre = $('transfer-log');
  const ts = new Date().toLocaleTimeString([], { hour12: false });
  pre.textContent += `[${ts}] ${line}\n`;
  pre.scrollTop = pre.scrollHeight;
}

function clearLog() {
  $('transfer-log').textContent = '';
}

function getSelectedDevice() {
  if (!state.config || !state.selectedDeviceId) return null;
  return state.config.devices.find((d) => d.id === state.selectedDeviceId) || null;
}

function isByojbDevice(dev) {
  return Boolean(dev && (dev.byojb || !dev.jailbreak));
}

function formatSerialPrefix(dev) {
  if (!dev) return '';
  if (dev.id === 'pw1') return 'B024 (Wi-Fi) · B01B–B020 (3G)';
  if (Array.isArray(dev.serialPrefixes) && dev.serialPrefixes.length > 1) {
    return dev.serialPrefixes.join(' / ');
  }
  return dev.serialPrefix || '';
}

function getManifestMeta(payloadRel) {
  if (!payloadRel || !state.manifest || !state.manifest.files) return null;
  return state.manifest.files[payloadRel] || null;
}

function supportsOneStepStock(dev) {
  if (!dev || isByojbDevice(dev) || !dev.cinderAllInOneBundle) return false;
  return state.k3FwBranch === '3.2.1+';
}

async function loadMetadata() {
  try {
    const [devRes, manRes] = await Promise.all([
      fetch('./devices.json', { cache: 'no-store' }),
      fetch('./payloads/manifest.json', { cache: 'no-store' }),
    ]);
    if (!devRes.ok) throw new Error(`Could not load devices.json (HTTP ${devRes.status})`);
    if (!manRes.ok) {
      throw new Error(
        `Installer payloads not built yet (HTTP ${manRes.status} for payloads/manifest.json). Run "make installer" to generate packages.`
      );
    }
    state.config = await devRes.json();
    state.manifest = await manRes.json();

    $('manifest-meta').textContent =
      `v${state.manifest.version} (${state.manifest.gitRev}) · ${Object.keys(state.manifest.files).length} packages`;
  } catch (err) {
    $('manifest-meta').textContent = 'Payloads unavailable';
    const box = $('manifest-error');
    box.innerHTML = `<strong>Installer Not Ready:</strong> ${escapeHtml(err.message)}`;
    box.classList.remove('hidden');
  }
}

function renderPrecheckRail() {
  const list = $('precheck-list');
  list.innerHTML = '';

  const rows = [
    {
      label: 'One-File Self-Contained Installer',
      detail: 'No unzipping, no KUAL, and no folder juggling — just drop the .bin file onto your Kindle drive root',
      status: 'ok',
      badge: 'READY',
    },
    {
      label: 'Before Copying Files',
      detail: 'Remove any leftover .bin or update.bin.tmp.partial files on your Kindle root, and ensure ≥ 40 MB free space',
      status: 'warn',
      badge: 'CHECK',
    },
    {
      label: 'Your Books & Notes Stay Safe',
      detail: 'Books (/documents/), notes (/notes/), and My Clippings.txt are never modified or deleted',
      status: 'ok',
      badge: 'SAFE',
    },
  ];

  for (const r of rows) {
    const li = document.createElement('li');
    li.className = 'precheck-row';
    li.innerHTML = `
      <div>
        <div class="precheck-label">${escapeHtml(r.label)}</div>
        <div class="precheck-detail">${escapeHtml(r.detail)}</div>
      </div>
      <span class="badge badge-${r.status}">${escapeHtml(r.badge)}</span>
    `;
    list.appendChild(li);
  }
}

function renderDeviceGrid() {
  const grid = $('device-grid');
  grid.innerHTML = '';
  if (!state.config) return;

  for (const dev of state.config.devices) {
    const btn = document.createElement('button');
    btn.type = 'button';
    btn.className = 'device-option' + (state.selectedDeviceId === dev.id ? ' selected' : '');
    const isByojb = isByojbDevice(dev);
    const stepTag = isByojb
      ? '1-step .bin'
      : (dev.cinderAllInOneBundle ? '1-step stock install' : '2-step stock install');
    const badgeHtml = isByojb ? '<span class="device-badge">BYOJB · FW 5.x</span>' : '';
    btn.innerHTML = `
      <div class="device-head">
        <span class="device-prefix">${escapeHtml(formatSerialPrefix(dev))}</span>
        ${badgeHtml}
      </div>
      <div class="device-name">${escapeHtml(dev.shortName)}</div>
      <div class="device-meta">${escapeHtml(dev.display)} · ${escapeHtml(stepTag)}</div>
    `;
    btn.addEventListener('click', () => {
      state.selectedDeviceId = dev.id;
      if (state.returningFromStage1 && dev.id !== state.lastStage1DeviceId) {
        state.returningFromStage1 = false;
        $('stage2-banner').classList.add('hidden');
      }
      renderDeviceGrid();
      updateActionPanel();
    });
    grid.appendChild(btn);
  }
}

function getDownloadItem(stage, dev) {
  if (!dev) throw new Error('No Kindle model selected');
  if (stage === 'cinder-allinone') {
    if (!dev.cinderAllInOneBundle) {
      throw new Error(`${dev.shortName} does not use a 1-step stock bundle`);
    }
    const payloadRel = dev.cinderAllInOneBundle;
    const filename = payloadRel.split('/').pop();
    return {
      stage,
      payloadRel,
      filename,
      meta: getManifestMeta(payloadRel),
    };
  }
  if (stage === 'jailbreak') {
    if (!dev.jailbreak) {
      throw new Error(`${dev.shortName} requires an existing jailbreak (no bundled jailbreak package)`);
    }
    const useLegacy = state.k3FwBranch === '3.0-3.2' && Boolean(dev.jailbreak.legacy30to32InstallOta);
    const payloadRel = useLegacy ? dev.jailbreak.legacy30to32InstallOta : dev.jailbreak.defaultInstallOta;
    const filename = payloadRel.split('/').pop();
    return {
      stage,
      payloadRel,
      filename,
      expectU006: Boolean(dev.jailbreak.expectU006),
      meta: getManifestMeta(payloadRel),
    };
  }
  if (stage === 'cinder-install') {
    const payloadRel = dev.cinderInstallBundle;
    const filename = payloadRel.split('/').pop();
    return {
      stage,
      payloadRel,
      filename,
      meta: getManifestMeta(payloadRel),
    };
  }
  if (stage === 'cinder-uninstall') {
    const removeExt = $('chk-remove-ext').checked;
    const payloadRel = removeExt ? dev.cinderFullUninstallOta : dev.cinderUninstallOta;
    const filename = payloadRel.split('/').pop();
    return {
      stage,
      payloadRel,
      filename,
      removeExtensionFiles: removeExt,
      meta: getManifestMeta(payloadRel),
    };
  }
  if (stage === 'jailbreak-uninstall') {
    if (!dev.jailbreak || !dev.jailbreak.uninstallOta) {
      throw new Error(`${dev.shortName} does not have a bundled jailbreak removal package`);
    }
    const payloadRel = dev.jailbreak.uninstallOta;
    const filename = payloadRel.split('/').pop();
    return {
      stage,
      payloadRel,
      filename,
      meta: getManifestMeta(payloadRel),
    };
  }
  throw new Error(`Unknown stage: ${stage}`);
}

function updateActionPanel() {
  const dev = getSelectedDevice();
  const canOperate = Boolean(dev && state.manifest);
  const isByojb = isByojbDevice(dev);

  $('jb-status-row').classList.toggle('hidden', isByojb);
  $('jb-stock').checked = state.jailbreakStatus === 'stock';
  $('jb-already').checked = state.jailbreakStatus === 'jailbroken';

  const stockLabel = $('jb-stock-label');
  if (dev && !isByojb && supportsOneStepStock(dev)) {
    stockLabel.textContent = 'Stock / Not Jailbroken (1 step!)';
  } else if (dev && !isByojb) {
    stockLabel.textContent = 'Stock / Not Jailbroken (2 quick steps)';
  } else {
    stockLabel.textContent = 'Stock / Not Jailbroken';
  }

  const jbHint = $('jb-hint');
  if (state.returningFromStage1) {
    jbHint.textContent = 'Step 1 (Jailbreak) finished — set to Already Jailbroken for Step 2 (CinderOS install).';
  } else if (dev && !isByojb && supportsOneStepStock(dev) && state.jailbreakStatus === 'stock') {
    jbHint.textContent =
      'FW 3.2.1+ installs the jailbreak + CinderOS + Parallel Boot in a single .bin file and a single reboot.';
  } else {
    jbHint.textContent =
      'Choose "Stock" if you have never jailbroken this Kindle (or just removed the jailbreak).';
  }

  const showK3Fw = Boolean(
    dev && !isByojb && dev.jailbreak && dev.jailbreak.needsFirmwareBranch && state.jailbreakStatus === 'stock'
  );
  $('k3-fw-section').classList.toggle('hidden', !showK3Fw);
  $('fw-321').checked = state.k3FwBranch === '3.2.1+';
  $('fw-30').checked = state.k3FwBranch === '3.0-3.2';

  const isInstall = state.mode === 'install';
  $('tab-install').classList.toggle('active', isInstall);
  $('tab-install').setAttribute('aria-selected', String(isInstall));
  $('tab-uninstall').classList.toggle('active', !isInstall);
  $('tab-uninstall').setAttribute('aria-selected', String(!isInstall));
  $('action-install').classList.toggle('hidden', !isInstall);
  $('action-uninstall').classList.toggle('hidden', isInstall);

  $('byojb-prereq-note').classList.toggle('hidden', !isByojb);

  const btnInstall = $('btn-run-install');

  if (!dev) {
    $('install-heading').textContent = 'Select Your Kindle Model Above';
    $('install-desc').textContent =
      'Choose your 4-character serial prefix (B008, B006, B00A, B009, or B024 / B01B–B020) to continue.';
    $('install-size-note').textContent = '';
    btnInstall.textContent = 'Select a Kindle Model';
    btnInstall.disabled = true;
  } else if (isByojb) {
    const item = getDownloadItem('cinder-install', dev);
    $('install-heading').textContent = `Install / Update CinderOS (${dev.shortName})`;
    if (!item.meta) {
      $('install-desc').textContent = `Package ${item.filename} is missing from manifest.json.`;
      $('install-size-note').textContent = '';
      btnInstall.textContent = 'Package Unavailable';
      btnInstall.disabled = true;
    } else {
      $('install-desc').innerHTML =
        `Downloads one self-contained signed package (<code>${escapeHtml(item.filename)}</code>) bundling CinderOS, 4 editorial font families, WordNet English dictionary, and the Upstart boot job (without modifying stock firmware). Just drop that single file onto your Kindle drive root — no unzipping needed!`;
      $('install-size-note').textContent =
        `Installer size: ${formatBytes(item.meta.size)} (1 file · ensure ≥ ${state.config.minFreeMB} MB free on Kindle · SHA-256 checked on download)`;
      btnInstall.textContent = `Download ${item.filename}`;
      btnInstall.disabled = !canOperate;
    }
  } else if (state.jailbreakStatus === 'stock' && supportsOneStepStock(dev)) {
    const item = getDownloadItem('cinder-allinone', dev);
    $('install-heading').textContent = `1-Step Stock Install: CinderOS (${dev.shortName})`;
    if (!item.meta) {
      $('install-desc').textContent = `Package ${item.filename} is missing from manifest.json. Rebuild payloads or select another option.`;
      $('install-size-note').textContent = '';
      btnInstall.textContent = 'Package Unavailable';
      btnInstall.disabled = true;
    } else {
      $('install-desc').innerHTML =
        `Downloads a single all-in-one installer (<code>${escapeHtml(item.filename)}</code>) that installs the jailbreak, unpacks CinderOS + 4 editorial fonts + WordNet dictionary, enables Parallel Boot, and reboots straight into <strong>CinderOS</strong> in one shot.`;
      $('install-size-note').textContent =
        `Installer size: ${formatBytes(item.meta.size)} (1 file · ensure ≥ ${state.config.minFreeMB} MB free on Kindle · SHA-256 checked on download)`;
      btnInstall.textContent = `Download 1-Step Installer (${item.filename})`;
      btnInstall.disabled = !canOperate;
    }
  } else if (state.jailbreakStatus === 'stock') {
    const item = getDownloadItem('jailbreak', dev);
    $('install-heading').textContent = `Step 1 of 2: Install Jailbreak Key (${dev.shortName})`;
    if (!item.meta) {
      $('install-desc').textContent = `Package ${item.filename} is missing from manifest.json.`;
      $('install-size-note').textContent = '';
      btnInstall.textContent = 'Package Unavailable';
      btnInstall.disabled = true;
    } else {
      $('install-desc').innerHTML =
        `Step 1 downloads the official untouched <strong>NiLuJe 0.13.N</strong> jailbreak package (<code>${escapeHtml(item.filename)}</code>) so Amazon's updater accepts CinderOS. After your Kindle reboots, continue to Step 2 (CinderOS + Parallel Boot).`;
      $('install-size-note').textContent = `Package size: ${formatBytes(item.meta.size)} (1 file · SHA-256 checked on download)`;
      btnInstall.textContent = `Step 1: Download ${item.filename}`;
      btnInstall.disabled = !canOperate;
    }
  } else {
    const item = getDownloadItem('cinder-install', dev);
    $('install-heading').textContent = `Install / Update CinderOS (${dev.shortName})`;
    if (!item.meta) {
      $('install-desc').textContent = `Package ${item.filename} is missing from manifest.json.`;
      $('install-size-note').textContent = '';
      btnInstall.textContent = 'Package Unavailable';
      btnInstall.disabled = true;
    } else {
      $('install-desc').innerHTML =
        `Downloads one self-contained signed installer (<code>${escapeHtml(item.filename)}</code>) bundling CinderOS, 4 editorial font families, WordNet English dictionary, and Parallel Boot. Just drag that single file onto your Kindle drive root — no unzipping needed!`;
      $('install-size-note').textContent =
        `Installer size: ${formatBytes(item.meta.size)} (1 file · ensure ≥ ${state.config.minFreeMB} MB free on Kindle · SHA-256 checked on download)`;
      btnInstall.textContent = `Download ${item.filename}`;
      btnInstall.disabled = !canOperate;
    }
  }

  $('jb-uninstall-section').classList.toggle('hidden', isByojb);
  const btnUninstall = $('btn-run-uninstall');
  const btnJbUninstall = $('btn-run-jb-uninstall');

  if (isByojb) {
    $('uninstall-ondevice-note').innerHTML =
      '<strong>Fastest Way (No Computer Needed):</strong> If your Paperwhite is running CinderOS, open <strong>Settings → System → Reset &amp; Uninstall</strong> directly on your Kindle to restore Stock Kindle OS while keeping your books, notes, fonts, and FW 5.x jailbreak.';
  } else {
    $('uninstall-ondevice-note').innerHTML =
      '<strong>Fastest Way (No Computer Needed):</strong> If your Kindle is running CinderOS, open <strong>Settings → System → Reset &amp; Uninstall</strong> directly on your Kindle to restore Stock Kindle OS (or factory stock) in one tap.';
  }

  if (!dev) {
    $('uninstall-desc').innerHTML =
      'Downloads a signed uninstaller (<code>Update_cinderos_*_uninstall.bin</code>) that removes CinderOS boot hooks. Your books (<code>/documents/</code>), <code>/notes/</code>, and <code>My Clippings.txt</code> are never touched.';
    btnUninstall.textContent = 'Download Stock Restore Package (.bin)';
    btnUninstall.disabled = true;
    btnJbUninstall.disabled = true;
  } else {
    const uninstallItem = getDownloadItem('cinder-uninstall', dev);
    if (isByojb) {
      $('uninstall-desc').innerHTML =
        `Downloads a signed uninstaller (<code>${escapeHtml(uninstallItem.filename)}</code>) that removes CinderOS's Upstart boot job${uninstallItem.removeExtensionFiles ? ' and <code>/extensions/crosspoint/</code>' : ' while keeping <code>/extensions/crosspoint/</code>'}. Your books (<code>/documents/</code>), <code>/notes/</code>, <code>My Clippings.txt</code>, fonts, and FW 5.x jailbreak stay intact.`;
    } else {
      $('uninstall-desc').innerHTML =
        `Downloads a signed uninstaller (<code>${escapeHtml(uninstallItem.filename)}</code>) that restores <code>/etc/rc5.d/</code> back to factory stock${uninstallItem.removeExtensionFiles ? ' and removes <code>/extensions/crosspoint/</code>' : ''}. Your books (<code>/documents/</code>), <code>/notes/</code>, and <code>My Clippings.txt</code> are never touched.`;
    }
    if (!uninstallItem.meta) {
      btnUninstall.textContent = 'Package Unavailable';
      btnUninstall.disabled = true;
    } else {
      btnUninstall.textContent = `Download ${uninstallItem.filename}`;
      btnUninstall.disabled = !canOperate;
    }

    if (!isByojb && dev.jailbreak && dev.jailbreak.uninstallOta) {
      const jbUninstallItem = getDownloadItem('jailbreak-uninstall', dev);
      btnJbUninstall.disabled = !canOperate || !jbUninstallItem.meta;
    } else {
      btnJbUninstall.disabled = true;
    }
  }
}

async function executeDownload(stage, device) {
  if (state.busy) return;
  state.busy = true;

  const item = getDownloadItem(stage, device);
  setStep(3);
  clearLog();
  $('write-error').classList.add('hidden');
  $('finish-instructions').classList.add('hidden');
  $('dxg-u006-callout').classList.add('hidden');
  $('btn-continue-stage2').classList.add('hidden');
  $('download-action-bar').classList.add('hidden');
  $('progress-block').classList.remove('hidden');
  $('progress-fill').style.width = '15%';
  $('progress-pct').textContent = '15%';
  $('progress-label').textContent = `Fetching & checking ${item.filename}…`;
  $('finish-title').textContent = 'Preparing Package…';
  $('finish-subtitle').textContent = 'Checking download integrity (SHA-256) in your browser before saving.';

  try {
    if (!item.meta) throw new Error(`Missing manifest entry for ${item.payloadRel}`);
    appendLog(`Fetching ./payloads/${item.payloadRel} (${formatBytes(item.meta.size)})…`);
    const res = await fetch(`./payloads/${item.payloadRel}`, { cache: 'no-store' });
    if (!res.ok) throw new Error(`Failed to fetch ${item.payloadRel} (HTTP ${res.status})`);
    const bytes = new Uint8Array(await res.arrayBuffer());

    $('progress-fill').style.width = '75%';
    $('progress-pct').textContent = '75%';
    $('progress-label').textContent = `Verifying SHA-256 checksum…`;

    if (bytes.byteLength !== item.meta.size) {
      throw new Error(`Size mismatch for ${item.filename}: expected ${item.meta.size}, got ${bytes.byteLength}`);
    }
    const actualSha = await sha256Hex(bytes);
    if (actualSha !== item.meta.sha256) {
      throw new Error(`SHA-256 mismatch for ${item.filename}: expected ${item.meta.sha256}, got ${actualSha}`);
    }
    appendLog(`Verified ${item.filename} (${formatBytes(bytes.byteLength)}, sha256=${actualSha.slice(0, 12)}…)`);

    const blob = new Blob([bytes], { type: 'application/octet-stream' });
    if (state.lastBlobUrl) URL.revokeObjectURL(state.lastBlobUrl);
    state.lastBlobUrl = URL.createObjectURL(blob);

    const a = document.createElement('a');
    a.href = state.lastBlobUrl;
    a.download = item.filename;
    document.body.appendChild(a);
    a.click();
    document.body.removeChild(a);

    const dlAgain = $('btn-download-again');
    dlAgain.href = state.lastBlobUrl;
    dlAgain.download = item.filename;
    dlAgain.textContent = `Download ${item.filename} Again`;
    $('download-action-bar').classList.remove('hidden');

    $('progress-fill').style.width = '100%';
    $('progress-pct').textContent = '100%';
    $('progress-label').textContent = 'Verified & downloaded!';

    renderFinishInstructions(item, device);
  } catch (err) {
    appendLog(`ERROR: ${err.message || err}`);
    const box = $('write-error');
    box.innerHTML = `<strong>Download Failed:</strong> ${escapeHtml(err.message || String(err))}`;
    box.classList.remove('hidden');
    $('finish-title').textContent = 'Package Preparation Failed';
    $('finish-subtitle').textContent = 'Check the verification log below.';
    $('log-details').open = true;
  } finally {
    state.busy = false;
  }
}

function renderFinishInstructions(item, device) {
  const list = $('kindle-steps-list');
  list.innerHTML = '';
  const callout = $('finish-callout');
  const addStep = (html) => {
    const li = document.createElement('li');
    li.innerHTML = `<span class="step-text">${html}</span>`;
    list.appendChild(li);
  };

  if (item.stage === 'cinder-allinone') {
    state.returningFromStage1 = false;
    $('finish-title').textContent = '1-Step Installer Downloaded — Copy to Kindle';
    $('finish-subtitle').textContent = `Download complete (${item.filename} for ${device.shortName}; SHA-256 matched manifest).`;
    callout.innerHTML =
      `<strong>One File, One Reboot!</strong> Copy <code>${escapeHtml(item.filename)}</code> to your Kindle drive root, eject, and tap <em>Update Your Kindle</em> — it installs the jailbreak, unpacks CinderOS, enables Parallel Boot, and reboots straight into <strong>CinderOS</strong>!`;

    addStep(`Plug your Kindle into USB and make sure there are no old <code>.bin</code> or <code>update.bin.tmp.partial</code> files in the top-level Kindle drive folder.`);
    addStep(`Copy <code>${escapeHtml(item.filename)}</code> directly into the <strong>top-level root</strong> of your Kindle drive (alongside <code>documents/</code> and <code>system/</code>). No unzipping needed! <strong>Keep the exact filename with no spaces</strong> (if your browser renamed it to <code>… (1).bin</code>, remove the <code> (1)</code>).`);
    addStep('<strong>Safely Eject</strong> your Kindle from your computer, then unplug the USB cable.');
    addStep('On your Kindle, press <kbd>Home</kbd> → <kbd>Menu</kbd> → <strong>Settings</strong> → <kbd>Menu</kbd> → <strong>Update Your Kindle</strong> → <strong>OK</strong>.');
    addStep('Wait ~30–45 seconds — your Kindle will install everything automatically and boot straight into the <strong>CinderOS Welcome Setup</strong>!');
  } else if (item.stage === 'jailbreak') {
    state.lastStage1DeviceId = device.id;
    $('finish-title').textContent = 'Step 1 Downloaded — Apply Jailbreak on Kindle';
    $('finish-subtitle').textContent = `Download complete (${item.filename} for ${device.shortName}; SHA-256 matched manifest).`;
    callout.innerHTML =
      `<strong>Step 1 Ready!</strong> Copy <code>${escapeHtml(item.filename)}</code> to your Kindle drive root, apply it on the Kindle, then continue to <strong>Step 2 (CinderOS + Parallel Boot)</strong>.`;

    if (item.expectU006) {
      $('dxg-u006-callout').classList.remove('hidden');
    }

    addStep(`Plug your Kindle into USB and make sure there are no old <code>.bin</code> or <code>update.bin.tmp.partial</code> files in the top-level Kindle drive folder.`);
    addStep(`Copy <code>${escapeHtml(item.filename)}</code> directly into the <strong>top-level root</strong> of your Kindle drive (alongside <code>documents/</code> and <code>system/</code>). <strong>Keep the exact filename with no spaces</strong> (remove any browser <code> (1)</code> suffix).`);
    addStep('<strong>Safely Eject</strong> your Kindle from your computer, then unplug the USB cable.');
    addStep('On your Kindle, press <kbd>Home</kbd> → <kbd>Menu</kbd> → <strong>Settings</strong> → <kbd>Menu</kbd> → <strong>Update Your Kindle</strong> → <strong>OK</strong>.');
    addStep('Wait ~20–40 seconds for your Kindle to reboot, plug it back into USB, and click <strong>Continue to Step 2</strong> below.');

    $('btn-continue-stage2').classList.remove('hidden');
  } else if (item.stage === 'cinder-install') {
    state.returningFromStage1 = false;
    $('finish-title').textContent = 'CinderOS Installer Downloaded — Copy to Kindle';
    $('finish-subtitle').textContent = `Download complete (${item.filename} for ${device.shortName}; SHA-256 matched manifest).`;
    if (isByojbDevice(device)) {
      callout.innerHTML =
        `<strong>Almost Done!</strong> Copy <code>${escapeHtml(item.filename)}</code> to your Kindle's root USB drive folder, safely eject, and tap <em>Update Your Kindle</em> — your Paperwhite verifies all 28 files, installs the Upstart boot job, and restarts into <strong>CinderOS</strong>.`;

      addStep(`Copy <code>${escapeHtml(item.filename)}</code> to your Kindle's root USB drive folder (alongside <code>documents/</code> and <code>system/</code> — keep the exact filename with no spaces and remove any leftover <code>.bin</code> files) and safely eject.`);
      addStep('On your Paperwhite, tap <strong>Menu (⋮) → Settings → Menu (⋮) → Update Your Kindle → OK</strong>.');
      addStep('Your Paperwhite verifies all 28 files, installs the Upstart boot job (without modifying stock firmware), and restarts into <strong>CinderOS</strong> (one-shot trial boot promotes to permanent Native Boot after 30 seconds).');
    } else {
      callout.innerHTML =
        `<strong>Almost Done!</strong> Copy <code>${escapeHtml(item.filename)}</code> to your Kindle drive root, eject, and tap <em>Update Your Kindle</em> — it unpacks CinderOS, enables Parallel Boot, and reboots straight into <strong>CinderOS</strong>.`;

      addStep(`Make sure there are no leftover <code>.bin</code> files in your Kindle drive root.`);
      addStep(`Copy <code>${escapeHtml(item.filename)}</code> directly into the <strong>top-level root</strong> of your Kindle drive (alongside <code>documents/</code> and <code>system/</code>). No unzipping needed! <strong>Keep the exact filename with no spaces</strong> (if your browser added <code> (1)</code>, rename it back or legacy jailbreaks may throw <code>U007</code>).`);
      addStep('<strong>Safely Eject</strong> your Kindle from your computer, then unplug the USB cable.');
      addStep('On your Kindle, press <kbd>Home</kbd> → <kbd>Menu</kbd> → <strong>Settings</strong> → <kbd>Menu</kbd> → <strong>Update Your Kindle</strong> → <strong>OK</strong>.');
      addStep('Wait ~30–45 seconds — your Kindle will unpack CinderOS, install Parallel Boot, and reboot automatically straight into <strong>CinderOS</strong>!');
    }
  } else if (item.stage === 'cinder-uninstall') {
    state.returningFromStage1 = false;
    $('finish-title').textContent = 'Stock Restore Package Downloaded';
    $('finish-subtitle').textContent = `Download complete (${item.filename} for ${device.shortName}; SHA-256 matched manifest).`;
    if (isByojbDevice(device)) {
      callout.innerHTML =
        `<strong>Stock Restore Ready!</strong> ${item.removeExtensionFiles ? 'This package removes the CinderOS Upstart boot job AND <code>/extensions/crosspoint/</code>.' : 'This package removes the CinderOS Upstart boot job while keeping <code>/extensions/crosspoint/</code>.'} Your books (<code>/documents/</code>), <code>/notes/</code>, <code>My Clippings.txt</code>, fonts, and FW 5.x jailbreak stay intact.`;

      addStep(`Copy <code>${escapeHtml(item.filename)}</code> to your Kindle's root USB drive folder (keep the exact filename with no spaces) and safely eject.`);
      addStep('If you are currently inside CinderOS, exit to Stock Kindle OS (<em>Settings → System → Power &amp; Session → Exit to Kindle OS</em>) — or uninstall directly on-device via <em>Settings → System → Reset &amp; Uninstall</em>.');
      addStep('In Stock Kindle OS on your Paperwhite, tap <strong>Menu (⋮) → Settings → Menu (⋮) → Update Your Kindle → OK</strong>.');
      addStep('Your Paperwhite will restart straight into Stock Amazon Kindle OS with your FW 5.x jailbreak intact.');
    } else {
      callout.innerHTML =
        `<strong>Stock Restore Ready!</strong> ${item.removeExtensionFiles ? 'This package removes all CinderOS rootfs hooks AND <code>/extensions/crosspoint/</code>.' : 'This package removes all CinderOS rootfs boot hooks.'} Your books (<code>/documents/</code>) and notes (<code>/notes/</code>) are never touched.`;

      addStep(`Copy <code>${escapeHtml(item.filename)}</code> into the <strong>top-level root</strong> of your Kindle drive. <strong>Keep the exact filename with no spaces</strong> (remove any browser <code> (1)</code> suffix).`);
      addStep('<strong>Safely Eject</strong> your Kindle and unplug USB.');
      addStep('If you are currently inside CinderOS, exit to Stock Kindle OS (<em>Settings → System → Power &amp; Session → Exit to Kindle OS</em>).');
      addStep('In Stock Kindle OS, press <kbd>Home</kbd> → <kbd>Menu</kbd> → <strong>Settings</strong> → <kbd>Menu</kbd> → <strong>Update Your Kindle</strong> → <strong>OK</strong>.');
      addStep('Your Kindle will reboot into 100% Stock Amazon Kindle OS.');
    }
  } else if (item.stage === 'jailbreak-uninstall') {
    $('finish-title').textContent = 'Jailbreak Removal Package Downloaded';
    $('finish-subtitle').textContent = `Download complete (${item.filename} for ${device.shortName}; SHA-256 matched manifest).`;
    callout.innerHTML =
      `<strong>Jailbreak Uninstaller Ready!</strong> Removes the NiLuJe 0.13.N developer key from your Kindle root partition.`;

    addStep(`Copy <code>${escapeHtml(item.filename)}</code> into the <strong>top-level root</strong> of your Kindle drive. <strong>Keep the exact filename with no spaces</strong> (remove any browser <code> (1)</code> suffix). <em>(Optional: create an empty file <code>linkjail/uninstall</code> inside the Kindle drive to also remove the <code>linkjail/</code> folder.)</em>`);
    addStep('<strong>Safely Eject</strong> your Kindle and unplug USB.');
    addStep('In Stock Kindle OS, press <kbd>Home</kbd> → <kbd>Menu</kbd> → <strong>Settings</strong> → <kbd>Menu</kbd> → <strong>Update Your Kindle</strong> → <strong>OK</strong>.');
    addStep('Wait for reboot — your Kindle is now completely back to factory stock.');
  }

  $('finish-instructions').classList.remove('hidden');
}

function enterConfigureStep() {
  if (state.returningFromStage1 && state.lastStage1DeviceId) {
    state.selectedDeviceId = state.lastStage1DeviceId;
    state.jailbreakStatus = 'jailbroken';
    $('stage2-banner').classList.remove('hidden');
  } else {
    $('stage2-banner').classList.add('hidden');
  }
  renderPrecheckRail();
  renderDeviceGrid();
  updateActionPanel();
  setStep(2);
}

function wireEvents() {
  $('ack-checkbox').addEventListener('change', (e) => {
    $('btn-safety-continue').disabled = !e.target.checked || !state.manifest;
  });

  $('btn-safety-continue').addEventListener('click', () => {
    state.returningFromStage1 = false;
    enterConfigureStep();
  });

  $('btn-back-safety').addEventListener('click', () => setStep(1));

  $('jb-stock').addEventListener('change', () => {
    state.jailbreakStatus = 'stock';
    state.returningFromStage1 = false;
    $('stage2-banner').classList.add('hidden');
    updateActionPanel();
  });
  $('jb-already').addEventListener('change', () => {
    state.jailbreakStatus = 'jailbroken';
    updateActionPanel();
  });
  $('fw-321').addEventListener('change', () => {
    state.k3FwBranch = '3.2.1+';
    updateActionPanel();
  });
  $('fw-30').addEventListener('change', () => {
    state.k3FwBranch = '3.0-3.2';
    updateActionPanel();
  });

  $('tab-install').addEventListener('click', () => {
    state.mode = 'install';
    updateActionPanel();
  });
  $('tab-uninstall').addEventListener('click', () => {
    state.mode = 'uninstall';
    updateActionPanel();
  });

  $('chk-remove-ext').addEventListener('change', () => {
    updateActionPanel();
  });

  $('btn-run-install').addEventListener('click', async () => {
    const dev = getSelectedDevice();
    if (!dev || !state.manifest) return;
    let stage = 'cinder-install';
    if (!isByojbDevice(dev) && state.jailbreakStatus === 'stock') {
      stage = supportsOneStepStock(dev) ? 'cinder-allinone' : 'jailbreak';
    }
    await executeDownload(stage, dev);
  });

  $('btn-run-uninstall').addEventListener('click', async () => {
    const dev = getSelectedDevice();
    if (!dev || !state.manifest) return;
    await executeDownload('cinder-uninstall', dev);
  });

  $('btn-run-jb-uninstall').addEventListener('click', async () => {
    const dev = getSelectedDevice();
    if (!dev || !state.manifest || isByojbDevice(dev) || !dev.jailbreak) return;
    await executeDownload('jailbreak-uninstall', dev);
  });

  $('btn-continue-stage2').addEventListener('click', () => {
    state.returningFromStage1 = true;
    state.jailbreakStatus = 'jailbroken';
    enterConfigureStep();
  });

  $('btn-finish-another').addEventListener('click', () => {
    state.returningFromStage1 = false;
    enterConfigureStep();
  });
}

async function init() {
  wireEvents();
  await loadMetadata();
  $('btn-safety-continue').disabled = !$('ack-checkbox').checked || !state.manifest;
}

init();
