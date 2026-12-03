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

function supportsOneStepStock(dev) {
  if (!dev || !dev.cinderAllInOneBundle) return false;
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
    const stepTag = dev.cinderAllInOneBundle ? '1-step stock install' : '2-step stock install';
    btn.innerHTML = `
      <div class="device-prefix">${escapeHtml(dev.serialPrefix)}</div>
      <div class="device-name">${escapeHtml(dev.shortName)}</div>
      <div class="device-meta">${escapeHtml(dev.display)} · ${escapeHtml(stepTag)}</div>
    `;
    btn.addEventListener('click', () => {
      state.selectedDeviceId = dev.id;
      renderDeviceGrid();
      updateActionPanel();
    });
    grid.appendChild(btn);
  }
}

function getDownloadItem(stage, dev) {
  if (stage === 'cinder-allinone') {
    const payloadRel = dev.cinderAllInOneBundle;
    const filename = payloadRel.split('/').pop();
    return {
      stage,
      payloadRel,
      filename,
      meta: state.manifest.files[payloadRel],
    };
  }
  if (stage === 'jailbreak') {
    const useLegacy = state.k3FwBranch === '3.0-3.2' && Boolean(dev.jailbreak.legacy30to32InstallOta);
    const payloadRel = useLegacy ? dev.jailbreak.legacy30to32InstallOta : dev.jailbreak.defaultInstallOta;
    const filename = payloadRel.split('/').pop();
    return {
      stage,
      payloadRel,
      filename,
      expectU006: Boolean(dev.jailbreak.expectU006),
      meta: state.manifest.files[payloadRel],
    };
  }
  if (stage === 'cinder-install') {
    const payloadRel = dev.cinderInstallBundle;
    const filename = payloadRel.split('/').pop();
    return {
      stage,
      payloadRel,
      filename,
      meta: state.manifest.files[payloadRel],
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
      meta: state.manifest.files[payloadRel],
    };
  }
  if (stage === 'jailbreak-uninstall') {
    const payloadRel = dev.jailbreak.uninstallOta;
    const filename = payloadRel.split('/').pop();
    return {
      stage,
      payloadRel,
      filename,
      meta: state.manifest.files[payloadRel],
    };
  }
  throw new Error(`Unknown stage: ${stage}`);
}

function updateActionPanel() {
  const dev = getSelectedDevice();
  const canOperate = Boolean(dev && state.manifest);

  $('jb-stock').checked = state.jailbreakStatus === 'stock';
  $('jb-already').checked = state.jailbreakStatus === 'jailbroken';

  const stockLabel = $('jb-stock-label');
  if (dev && supportsOneStepStock(dev)) {
    stockLabel.textContent = 'Stock / Not Jailbroken (1 step!)';
  } else if (dev) {
    stockLabel.textContent = 'Stock / Not Jailbroken (2 quick steps)';
  } else {
    stockLabel.textContent = 'Stock / Not Jailbroken';
  }

  const jbHint = $('jb-hint');
  if (state.returningFromStage1) {
    jbHint.textContent = 'Step 1 (Jailbreak) finished — set to Already Jailbroken for Step 2 (CinderOS install).';
  } else if (dev && supportsOneStepStock(dev) && state.jailbreakStatus === 'stock') {
    jbHint.textContent =
      'FW 3.2.1+ installs the jailbreak + CinderOS + Parallel Boot in a single .bin file and a single reboot.';
  } else {
    jbHint.textContent =
      'Choose "Stock" if you have never jailbroken this Kindle (or just removed the jailbreak).';
  }

  const showK3Fw = Boolean(dev && dev.jailbreak.needsFirmwareBranch && state.jailbreakStatus === 'stock');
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

  const btnInstall = $('btn-run-install');

  if (!dev) {
    $('install-heading').textContent = 'Select Your Kindle Model Above';
    $('install-desc').textContent = 'Choose your 4-character serial prefix (B008, B006, B00A, or B009) to continue.';
    $('install-size-note').textContent = '';
    btnInstall.textContent = 'Select a Kindle Model';
    btnInstall.disabled = true;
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

  $('btn-run-uninstall').disabled = !canOperate;
  $('btn-run-jb-uninstall').disabled = !canOperate;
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
    callout.innerHTML =
      `<strong>Almost Done!</strong> Copy <code>${escapeHtml(item.filename)}</code> to your Kindle drive root, eject, and tap <em>Update Your Kindle</em> — it unpacks CinderOS, enables Parallel Boot, and reboots straight into <strong>CinderOS</strong>.`;

    addStep(`Make sure there are no leftover <code>.bin</code> files in your Kindle drive root.`);
    addStep(`Copy <code>${escapeHtml(item.filename)}</code> directly into the <strong>top-level root</strong> of your Kindle drive (alongside <code>documents/</code> and <code>system/</code>). No unzipping needed! <strong>Keep the exact filename with no spaces</strong> (if your browser added <code> (1)</code>, rename it back or legacy jailbreaks may throw <code>U007</code>).`);
    addStep('<strong>Safely Eject</strong> your Kindle from your computer, then unplug the USB cable.');
    addStep('On your Kindle, press <kbd>Home</kbd> → <kbd>Menu</kbd> → <strong>Settings</strong> → <kbd>Menu</kbd> → <strong>Update Your Kindle</strong> → <strong>OK</strong>.');
    addStep('Wait ~30–45 seconds — your Kindle will unpack CinderOS, install Parallel Boot, and reboot automatically straight into <strong>CinderOS</strong>!');
  } else if (item.stage === 'cinder-uninstall') {
    state.returningFromStage1 = false;
    $('finish-title').textContent = 'Stock Restore Package Downloaded';
    $('finish-subtitle').textContent = `Download complete (${item.filename} for ${device.shortName}; SHA-256 matched manifest).`;
    callout.innerHTML =
      `<strong>Stock Restore Ready!</strong> ${item.removeExtensionFiles ? 'This package removes all CinderOS rootfs hooks AND <code>/extensions/crosspoint/</code>.' : 'This package removes all CinderOS rootfs boot hooks.'} Your books (<code>/documents/</code>) and notes (<code>/notes/</code>) are never touched.`;

    addStep(`Copy <code>${escapeHtml(item.filename)}</code> into the <strong>top-level root</strong> of your Kindle drive. <strong>Keep the exact filename with no spaces</strong> (remove any browser <code> (1)</code> suffix).`);
    addStep('<strong>Safely Eject</strong> your Kindle and unplug USB.');
    addStep('If you are currently inside CinderOS, exit to Stock Kindle OS (<em>Settings → System → Power &amp; Session → Exit to Kindle OS</em>).');
    addStep('In Stock Kindle OS, press <kbd>Home</kbd> → <kbd>Menu</kbd> → <strong>Settings</strong> → <kbd>Menu</kbd> → <strong>Update Your Kindle</strong> → <strong>OK</strong>.');
    addStep('Your Kindle will reboot into 100% Stock Amazon Kindle OS.');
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

  $('btn-run-install').addEventListener('click', async () => {
    const dev = getSelectedDevice();
    if (!dev || !state.manifest) return;
    let stage = 'cinder-install';
    if (state.jailbreakStatus === 'stock') {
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
    if (!dev || !state.manifest) return;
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
