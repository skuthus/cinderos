// CinderOS Web Installer — State Machine & UI Controller
// Supports both Guided Download Mode (works on Linux, Windows, macOS & all browsers)
// and Direct Browser USB Write (Chrome/Edge File System Access API on supported paths).

import {
  formatBytes,
  isFsAccessSupported,
  pickKindleDirectory,
  removeEntryIfExists,
  sha256Hex,
  writeTextFile,
  writeVerifiedPayloadFile,
} from './fs-client.js';
import { getAdapterForDevice, inspectConnectedKindle } from './adapters/registry.js';
import { isLegacy30to32Firmware } from './adapters/legacy-kindle.js';

const state = {
  step: 1,
  transferMode: 'download', // 'download' | 'usb'
  config: null,
  manifest: null,
  rootHandle: null,
  inspection: null,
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
  $('panel-connect').classList.toggle('hidden', stepNum !== 2);
  $('panel-configure').classList.toggle('hidden', stepNum !== 3);
  $('panel-finish').classList.toggle('hidden', stepNum !== 4);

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

async function loadMetadata() {
  try {
    const [devRes, manRes] = await Promise.all([
      fetch('./devices.json', { cache: 'no-store' }),
      fetch('./payloads/manifest.json', { cache: 'no-store' }),
    ]);
    if (!devRes.ok) throw new Error(`Could not load devices.json (HTTP ${devRes.status})`);
    if (!manRes.ok) {
      throw new Error(
        `Installer payloads not built yet (HTTP ${manRes.status} for payloads/manifest.json). Run "make installer" to generate signed packages.`
      );
    }
    state.config = await devRes.json();
    state.manifest = await manRes.json();

    $('manifest-meta').textContent =
      `v${state.manifest.version} (${state.manifest.gitRev}) · ${Object.keys(state.manifest.files).length} verified files`;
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

  if (state.transferMode === 'download') {
    const rows = [
      {
        label: 'Transfer Method',
        detail: 'Guided Download Mode — 1 single self-contained .bin file per step (no unzipping required)',
        status: 'ok',
        badge: 'READY',
      },
      {
        label: 'Before Copying Files',
        detail: 'Delete any leftover .bin or update.bin.tmp.partial files from the Kindle drive root, and ensure ≥ 40 MB free space',
        status: 'warn',
        badge: 'CHECK',
      },
      {
        label: 'Data Safety',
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
    $('precheck-blocker').classList.add('hidden');
    return;
  }

  const info = state.inspection;
  const rows = [];

  rows.push({
    label: 'Kindle USB Volume',
    detail: info.isKindleVolume
      ? `Found system/ and documents/ on "${info.volumeName}"`
      : `Selected folder "${info.volumeName}" is missing system/ or documents/. Pick the top-level Kindle drive.`,
    status: info.isKindleVolume ? 'ok' : 'fail',
    badge: info.isKindleVolume ? 'PASS' : 'FAIL',
  });

  rows.push({
    label: 'USB Write Permission',
    detail: info.isWritable
      ? 'Drive is writable (verified with temporary probe)'
      : 'Drive is read-only or write permission was denied.',
    status: info.isWritable ? 'ok' : 'fail',
    badge: info.isWritable ? 'PASS' : 'FAIL',
  });

  if (info.staleRootFiles.length === 0) {
    rows.push({
      label: 'Clean Kindle Root',
      detail: 'No conflicting .bin or .partial files in root folder',
      status: 'ok',
      badge: 'PASS',
    });
  } else {
    rows.push({
      label: 'Existing Root Update Files',
      detail: `Will auto-clean before writing: ${info.staleRootFiles.join(', ')}`,
      status: 'warn',
      badge: 'CLEAN',
    });
  }

  const fwText = info.firmware.display
    ? `Detected firmware ${info.firmware.display}`
    : 'Firmware version not exposed over USB (normal on many stock Kindles)';
  const jbText = info.jailbreakDetected
    ? `Jailbreak indicators found (${info.jbIndicators.join(', ')})`
    : 'No jailbreak folders detected — assuming stock Kindle unless you select otherwise below';
  rows.push({
    label: 'Firmware & Jailbreak State',
    detail: `${fwText} · ${jbText}`,
    status: info.jailbreakDetected ? 'ok' : 'warn',
    badge: info.jailbreakDetected ? 'JAILBROKEN' : 'STOCK',
  });

  const ex = info.existingCinder;
  rows.push({
    label: 'Existing CinderOS Installation',
    detail: ex.installed
      ? `CinderOS already installed (${ex.nativeBootEnabled ? 'Parallel Boot active' : 'Parallel Boot off'}) — books, notes, and reading progress will be preserved`
      : 'Fresh install — your existing books (/documents/) and clippings will stay untouched',
    status: 'ok',
    badge: ex.installed ? 'UPGRADE' : 'FRESH',
  });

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

  const blocker = $('precheck-blocker');
  if (!info.isKindleVolume || !info.isWritable) {
    blocker.innerHTML =
      '<strong>Precheck Failed:</strong> Please select the top-level mounted Kindle drive, or switch to <strong>Guided Download</strong>.';
    blocker.classList.remove('hidden');
  } else {
    blocker.classList.add('hidden');
  }
}

function renderDeviceGrid() {
  const grid = $('device-grid');
  grid.innerHTML = '';
  for (const dev of state.config.devices) {
    const btn = document.createElement('button');
    btn.type = 'button';
    btn.className = `device-card${state.selectedDeviceId === dev.id ? ' selected' : ''}`;
    btn.innerHTML = `
      <span class="device-prefix">${escapeHtml(dev.serialPrefix)}</span>
      <span class="device-name">${escapeHtml(dev.shortName)}</span>
      <span class="device-spec">${escapeHtml(dev.display)} · ${escapeHtml(dev.firmwareNotes)}</span>
    `;
    btn.addEventListener('click', () => {
      state.selectedDeviceId = dev.id;
      renderDeviceGrid();
      updateActionPanel();
    });
    grid.appendChild(btn);
  }
}

function getGuidedDownloadItem(stage, dev) {
  if (stage === 'jailbreak') {
    const useLegacy = state.k3FwBranch === '3.0-3.2' && Boolean(dev.jailbreak.legacy30to32InstallOta);
    const payloadRel = useLegacy ? dev.jailbreak.legacy30to32InstallOta : dev.jailbreak.defaultInstallOta;
    const filename = payloadRel.split('/').pop();
    return {
      stage,
      payloadRel,
      filename,
      isZip: false,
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
      otaFilename: filename,
      isZip: false,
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
      isZip: false,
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
      isZip: false,
      meta: state.manifest.files[payloadRel],
    };
  }
  throw new Error(`Unknown stage: ${stage}`);
}

function updateActionPanel() {
  const isUsb = state.transferMode === 'usb';
  const info = state.inspection;
  const dev = getSelectedDevice();
  const canOperate = isUsb
    ? Boolean(info && info.isKindleVolume && info.isWritable && dev && state.manifest)
    : Boolean(dev && state.manifest);

  $('jb-stock').checked = state.jailbreakStatus === 'stock';
  $('jb-already').checked = state.jailbreakStatus === 'jailbroken';

  const jbHint = $('jb-hint');
  if (state.returningFromStage1) {
    jbHint.textContent = 'Step 1 (Jailbreak) finished — set to Already Jailbroken for Step 2 (CinderOS install).';
  } else if (isUsb && info && info.jailbreakDetected) {
    jbHint.textContent = `Auto-detected jailbreak markers (${info.jbIndicators.join(', ')}). You can change this if needed.`;
  } else if (isUsb) {
    jbHint.textContent = 'No jailbreak folders were found on USB. Choose "Stock" if this Kindle has never been jailbroken.';
  } else {
    jbHint.textContent = 'Choose "Stock" if you have never jailbroken this Kindle (or just uninstalled the jailbreak).';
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
  const skipDictWrap = $('skip-dict-wrap');

  if (!dev) {
    $('install-heading').textContent = 'Select Your Kindle Model Above';
    $('install-desc').textContent = 'Choose your 4-character serial prefix (B008, B006, B00A, or B009) to continue.';
    $('install-size-note').textContent = '';
    skipDictWrap.classList.add('hidden');
    btnInstall.textContent = 'Select a Kindle Model';
    btnInstall.disabled = true;
  } else if (state.jailbreakStatus === 'stock') {
    const adapter = getAdapterForDevice(dev);
    const plan = adapter.buildJailbreakPlan(dev, state.manifest, {
      useLegacy30to32: state.k3FwBranch === '3.0-3.2',
    });
    $('install-heading').textContent = `Step 1 of 2: Install Jailbreak Key (${dev.shortName})`;
    $('install-desc').innerHTML =
      `Because this Kindle is stock, Step 1 prepares the official untouched <strong>NiLuJe 0.13.N</strong> jailbreak package (<code>${escapeHtml(plan.otaFilename)}</code>) so Amazon's updater accepts CinderOS. After your Kindle reboots, continue to Step 2 (CinderOS + Parallel Boot).`;
    $('install-size-note').textContent = `Package size: ${formatBytes(plan.totalBytes)} (1 file, SHA-256 verified)`;
    skipDictWrap.classList.add('hidden');
    btnInstall.textContent = isUsb
      ? 'Start Step 1: Write Jailbreak Package'
      : 'Step 1: Download Jailbreak Package (.bin)';
    btnInstall.disabled = !canOperate;
  } else if (isUsb) {
    const hasDict = Boolean(info && info.existingCinder.hasDict);
    skipDictWrap.classList.toggle('hidden', !hasDict);
    const skipExistingDictionary = hasDict && $('chk-skip-dict').checked;

    const adapter = getAdapterForDevice(dev);
    const plan = adapter.buildCinderInstallPlan(dev, state.manifest, { skipExistingDictionary });
    const isUpgrade = Boolean(info && info.existingCinder.installed);

    $('install-heading').textContent = isUpgrade
      ? `Update CinderOS (${dev.shortName})`
      : `Install CinderOS + Parallel Boot (${dev.shortName})`;
    $('install-desc').innerHTML =
      `Copies CinderOS runtime, Bitter typography${skipExistingDictionary ? '' : ', WordNet English dictionary'}, and signed Parallel Boot installer (<code>${escapeHtml(plan.otaFilename)}</code>). Your books and notes are never touched.`;
    $('install-size-note').textContent =
      `Transfer size: ${formatBytes(plan.totalBytes)} across ${plan.copies.length} files (ensure ≥ ${state.config.minFreeMB} MB free on Kindle · SHA-256 verified)`;
    btnInstall.textContent = isUpgrade ? 'Update CinderOS (Parallel Boot)' : 'Install CinderOS (Parallel Boot)';
    btnInstall.disabled = !canOperate;
  } else {
    skipDictWrap.classList.add('hidden');
    const item = getGuidedDownloadItem('cinder-install', dev);
    $('install-heading').textContent = `Install CinderOS + Parallel Boot (${dev.shortName})`;
    $('install-desc').innerHTML =
      `Downloads one self-contained signed installer (<code>${escapeHtml(item.filename)}</code>) bundling CinderOS, Bitter fonts, WordNet English dictionary, and Parallel Boot. Just drag that single file onto your Kindle drive root — no unzipping needed!`;
    $('install-size-note').textContent =
      `Installer size: ${formatBytes(item.meta.size)} (1 file · ensure ≥ ${state.config.minFreeMB} MB free on Kindle · SHA-256 verified)`;
    btnInstall.textContent = `Download ${item.filename}`;
    btnInstall.disabled = !canOperate;
  }

  $('btn-run-uninstall').textContent = isUsb
    ? 'Prepare Stock Restore'
    : 'Download Stock Restore Package (.bin)';
  $('btn-run-jb-uninstall').textContent = isUsb
    ? 'Prepare Jailbreak Removal (.bin)'
    : 'Download Jailbreak Removal (.bin)';
  $('btn-run-uninstall').disabled = !canOperate;
  $('btn-run-jb-uninstall').disabled = !canOperate;
}

function enterGuidedDownloadMode() {
  state.transferMode = 'download';
  state.rootHandle = null;
  state.inspection = null;
  if (state.returningFromStage1 && state.lastStage1DeviceId) {
    state.selectedDeviceId = state.lastStage1DeviceId;
    state.jailbreakStatus = 'jailbroken';
  }
  $('volume-summary').textContent = 'Guided Download Mode — verified files tailored to your Kindle.';
  $('btn-repick-kindle').textContent = 'Switch Transfer Mode';
  renderPrecheckRail();
  renderDeviceGrid();
  updateActionPanel();
  setStep(3);
}

async function handlePickKindle() {
  $('connect-error').classList.add('hidden');
  try {
    const handle = await pickKindleDirectory();
    state.transferMode = 'usb';
    state.rootHandle = handle;

    const inspection = await inspectConnectedKindle(handle, state.config.devices);
    state.inspection = inspection;

    if (state.returningFromStage1 && state.lastStage1DeviceId) {
      state.selectedDeviceId = state.lastStage1DeviceId;
    } else if (inspection.detectedDevice) {
      state.selectedDeviceId = inspection.detectedDevice.id;
    }

    if (state.returningFromStage1) {
      state.jailbreakStatus = 'jailbroken';
    } else {
      state.jailbreakStatus = inspection.jailbreakDetected ? 'jailbroken' : 'stock';
    }

    state.k3FwBranch = isLegacy30to32Firmware(inspection.firmware) ? '3.0-3.2' : '3.2.1+';

    $('volume-summary').textContent = `Direct USB Drive: ${inspection.volumeName}`;
    $('btn-repick-kindle').textContent = 'Change Drive / Mode';
    renderPrecheckRail();
    renderDeviceGrid();
    updateActionPanel();
    setStep(3);
  } catch (err) {
    if (err && err.name === 'AbortError') {
      const box = $('connect-error');
      box.innerHTML =
        '<strong>Browser Blocked or Cancelled Folder Selection:</strong> On Linux (<code>/run/media/…</code>) and some Windows drives, Chrome blocks top-level USB drives with <em>"contains system files"</em>. Click <strong>Continue with Guided Download</strong> above instead — it works identically with zero browser restrictions.';
      box.classList.remove('hidden');
      return;
    }
    const box = $('connect-error');
    box.innerHTML = `<strong>Could Not Open Kindle Drive:</strong> ${escapeHtml(err.message || String(err))}`;
    box.classList.remove('hidden');
  }
}

async function executeGuidedDownload(stage, device) {
  if (state.busy) return;
  state.busy = true;

  const item = getGuidedDownloadItem(stage, device);
  setStep(4);
  clearLog();
  $('write-error').classList.add('hidden');
  $('finish-instructions').classList.add('hidden');
  $('dxg-u006-callout').classList.add('hidden');
  $('btn-continue-stage2').classList.add('hidden');
  $('download-action-bar').classList.add('hidden');
  $('progress-block').classList.remove('hidden');
  $('progress-fill').style.width = '15%';
  $('progress-pct').textContent = '15%';
  $('progress-label').textContent = `Fetching & SHA-256 verifying ${item.filename}…`;
  $('finish-title').textContent = `Preparing ${item.filename}…`;
  $('finish-subtitle').textContent = 'Verifying SHA-256 integrity before starting download.';

  try {
    const url = `./payloads/${item.payloadRel}`;
    appendLog(`Downloading ${item.payloadRel} (${formatBytes(item.meta.size)})…`);
    const res = await fetch(url, { cache: 'no-store' });
    if (!res.ok) throw new Error(`Failed to fetch ${item.payloadRel} (HTTP ${res.status})`);
    const buf = await res.arrayBuffer();

    $('progress-fill').style.width = '75%';
    $('progress-pct').textContent = '75%';
    $('progress-label').textContent = 'Verifying SHA-256 checksum…';

    if (buf.byteLength !== item.meta.size) {
      throw new Error(`Size mismatch (expected ${item.meta.size}, got ${buf.byteLength})`);
    }
    const actualSha = await sha256Hex(buf);
    if (actualSha !== item.meta.sha256) {
      throw new Error(`SHA-256 verification failed for ${item.filename}`);
    }
    appendLog(`Verified SHA-256: ${actualSha}`);

    if (state.lastBlobUrl) {
      URL.revokeObjectURL(state.lastBlobUrl);
    }
    const blob = new Blob([buf], { type: item.isZip ? 'application/zip' : 'application/octet-stream' });
    const blobUrl = URL.createObjectURL(blob);
    state.lastBlobUrl = blobUrl;

    const dlBtn = $('btn-download-again');
    dlBtn.href = blobUrl;
    dlBtn.download = item.filename;
    dlBtn.textContent = `Download ${item.filename} Again (${formatBytes(item.meta.size)})`;
    $('download-action-bar').classList.remove('hidden');

    // Trigger automatic download
    const a = document.createElement('a');
    a.href = blobUrl;
    a.download = item.filename;
    document.body.appendChild(a);
    a.click();
    a.remove();

    $('progress-fill').style.width = '100%';
    $('progress-pct').textContent = '100%';
    $('progress-label').textContent = `Verified & downloaded ${item.filename}.`;
    appendLog(`Download started: ${item.filename}`);

    renderDownloadFinishInstructions(item, device);
  } catch (err) {
    appendLog(`ERROR: ${err.message || String(err)}`);
    $('finish-title').textContent = 'Download Failed';
    $('finish-subtitle').textContent = 'Verification failed before saving the file.';
    const box = $('write-error');
    box.innerHTML = `<strong>Error:</strong> ${escapeHtml(err.message || String(err))}`;
    box.classList.remove('hidden');
    $('log-details').open = true;
    $('finish-instructions').classList.remove('hidden');
    $('finish-callout').classList.add('hidden');
    $('kindle-steps-list').innerHTML = '';
  } finally {
    state.busy = false;
  }
}

function renderDownloadFinishInstructions(item, device) {
  const stepsEl = $('kindle-steps-list');
  const callout = $('finish-callout');
  callout.classList.remove('hidden');
  stepsEl.innerHTML = '';

  const addStep = (html) => {
    const li = document.createElement('li');
    li.innerHTML = `<div>${html}</div>`;
    stepsEl.appendChild(li);
  };

  if (item.stage === 'jailbreak') {
    state.lastStage1DeviceId = device.id;
    $('finish-title').textContent = 'Step 1 Downloaded — Apply Jailbreak on Kindle';
    $('finish-subtitle').textContent = `SHA-256 verified ${item.filename} for ${device.shortName}.`;
    callout.innerHTML =
      `<strong>Step 1 Ready!</strong> Copy the downloaded <code>${escapeHtml(item.filename)}</code> to your Kindle drive root, apply it on the Kindle, then continue to <strong>Step 2 (CinderOS + Parallel Boot)</strong>.`;

    if (item.expectU006) {
      $('dxg-u006-callout').classList.remove('hidden');
    }

    addStep(`Make sure there are no old <code>.bin</code> or <code>update.bin.tmp.partial</code> files in the top-level Kindle drive folder.`);
    addStep(`Copy <code>${escapeHtml(item.filename)}</code> directly into the <strong>top-level root</strong> of your Kindle drive (alongside <code>documents/</code> and <code>system/</code>). <strong>Keep the exact filename with no spaces</strong> (if your browser renamed it to <code>… (1).bin</code>, remove the <code> (1)</code> or the Kindle will fail with <code>U007</code>).`);
    addStep('<strong>Safely Eject</strong> your Kindle from your computer, then unplug the USB cable.');
    addStep('On your Kindle, press <kbd>Home</kbd> → <kbd>Menu</kbd> → <strong>Settings</strong> → <kbd>Menu</kbd> → <strong>Update Your Kindle</strong> → <strong>OK</strong>.');
    addStep('Wait ~20–40 seconds for your Kindle to reboot, plug it back into USB, and click <strong>Continue to Step 2</strong> below.');

    $('btn-continue-stage2').classList.remove('hidden');
  } else if (item.stage === 'cinder-install') {
    state.returningFromStage1 = false;
    $('finish-title').textContent = 'CinderOS Installer Downloaded — Copy to Kindle';
    $('finish-subtitle').textContent = `SHA-256 verified ${item.filename} for ${device.shortName}.`;
    callout.innerHTML =
      `<strong>Almost Done!</strong> Copy the single file <code>${escapeHtml(item.filename)}</code> to your Kindle drive root, eject, and tap <em>Update Your Kindle</em> — it unpacks CinderOS, enables Parallel Boot, and reboots straight into <strong>CinderOS</strong>.`;

    addStep(`Make sure there are no leftover <code>.bin</code> files in your Kindle drive root.`);
    addStep(`Copy <code>${escapeHtml(item.filename)}</code> directly into the <strong>top-level root</strong> of your Kindle drive (alongside <code>documents/</code> and <code>system/</code>). No unzipping needed! <strong>Keep the exact filename with no spaces</strong> (if your browser added <code> (1)</code>, rename it back or the Kindle will throw <code>U007</code>).`);
    addStep('<strong>Safely Eject</strong> your Kindle from your computer, then unplug the USB cable.');
    addStep('On your Kindle, press <kbd>Home</kbd> → <kbd>Menu</kbd> → <strong>Settings</strong> → <kbd>Menu</kbd> → <strong>Update Your Kindle</strong> → <strong>OK</strong>.');
    addStep('Wait ~30–45 seconds — your Kindle will unpack CinderOS, install Parallel Boot, and reboot automatically straight into <strong>CinderOS</strong>!');
  } else if (item.stage === 'cinder-uninstall') {
    state.returningFromStage1 = false;
    $('finish-title').textContent = 'Stock Restore Package Downloaded';
    $('finish-subtitle').textContent = `SHA-256 verified ${item.filename} for ${device.shortName}.`;
    callout.innerHTML =
      `<strong>Stock Restore Ready!</strong> ${item.removeExtensionFiles ? 'This package removes all CinderOS rootfs hooks AND <code>/extensions/crosspoint/</code>.' : 'This package removes all CinderOS rootfs boot hooks.'} Your books (<code>/documents/</code>) and notes (<code>/notes/</code>) are never touched.`;

    addStep(`Copy <code>${escapeHtml(item.filename)}</code> into the <strong>top-level root</strong> of your Kindle drive. <strong>Keep the exact filename with no spaces</strong> (remove any browser <code> (1)</code> suffix or the Kindle will throw <code>U007</code>).`);
    addStep('<strong>Safely Eject</strong> your Kindle and unplug USB.');
    addStep('If you are currently inside CinderOS, exit to Stock Kindle OS (<em>Settings → System → Power &amp; Session → Exit to Kindle OS</em>, or delete <code>extensions/crosspoint/native_boot</code> over USB and reboot).');
    addStep('In Stock Kindle OS, press <kbd>Home</kbd> → <kbd>Menu</kbd> → <strong>Settings</strong> → <kbd>Menu</kbd> → <strong>Update Your Kindle</strong> → <strong>OK</strong>.');
    addStep('Your Kindle will reboot into 100% Stock Amazon Kindle OS.');
  } else if (item.stage === 'jailbreak-uninstall') {
    $('finish-title').textContent = 'Jailbreak Removal Package Downloaded';
    $('finish-subtitle').textContent = `SHA-256 verified ${item.filename} for ${device.shortName}.`;
    callout.innerHTML =
      `<strong>Jailbreak Uninstaller Ready!</strong> Removes the NiLuJe 0.13.N developer key from your Kindle root partition.`;

    addStep(`Copy <code>${escapeHtml(item.filename)}</code> into the <strong>top-level root</strong> of your Kindle drive. <strong>Keep the exact filename with no spaces</strong> (remove any browser <code> (1)</code> suffix or the Kindle will throw <code>U007</code>). <em>(Optional: create an empty file <code>linkjail/uninstall</code> inside the Kindle drive to also remove the <code>linkjail/</code> folder.)</em>`);
    addStep('<strong>Safely Eject</strong> your Kindle and unplug USB.');
    addStep('In Stock Kindle OS, press <kbd>Home</kbd> → <kbd>Menu</kbd> → <strong>Settings</strong> → <kbd>Menu</kbd> → <strong>Update Your Kindle</strong> → <strong>OK</strong>.');
    addStep('Wait for reboot — your Kindle is now completely back to factory stock.');
  }

  $('finish-instructions').classList.remove('hidden');
}

async function executeUsbPlan(plan, device) {
  if (state.busy) return;
  state.busy = true;

  setStep(4);
  clearLog();
  $('write-error').classList.add('hidden');
  $('finish-instructions').classList.add('hidden');
  $('dxg-u006-callout').classList.add('hidden');
  $('btn-continue-stage2').classList.add('hidden');
  $('download-action-bar').classList.add('hidden');
  $('progress-block').classList.remove('hidden');
  $('progress-fill').style.width = '0%';
  $('progress-pct').textContent = '0%';
  $('progress-label').textContent = 'Cleaning stale root update files…';
  $('finish-title').textContent = 'Writing Verified Files to Kindle…';
  $('finish-subtitle').textContent =
    'Please wait — do not disconnect USB until all files are SHA-256 verified.';

  try {
    if (state.inspection && state.inspection.staleRootFiles.length > 0) {
      for (const staleName of state.inspection.staleRootFiles) {
        appendLog(`Cleaning stale root file: ${staleName}`);
        await removeEntryIfExists(state.rootHandle, staleName);
      }
    }

    if (plan.stage === 'cinder-uninstall') {
      appendLog('Disabling Parallel Boot USB triggers immediately (native_boot removed, disable_autostart created)…');
      await removeEntryIfExists(state.rootHandle, 'extensions/crosspoint/native_boot');
      await removeEntryIfExists(state.rootHandle, 'extensions/crosspoint/autostart');
      try {
        await writeTextFile(state.rootHandle, 'extensions/crosspoint/disable_autostart', 'disabled-by-web-installer\n');
        if (plan.removeExtensionFiles) {
          await writeTextFile(state.rootHandle, 'extensions/crosspoint/.remove_on_uninstall', '1\n');
          appendLog('Marked /extensions/crosspoint/ for clean removal after stock boot restore.');
        } else {
          await removeEntryIfExists(state.rootHandle, 'extensions/crosspoint/.remove_on_uninstall');
        }
      } catch {
        // Fine if extensions/crosspoint did not exist
      }
    } else if (plan.stage === 'jailbreak-uninstall') {
      try {
        await writeTextFile(state.rootHandle, 'linkjail/uninstall', '1\n');
        appendLog('Created linkjail/uninstall flag so NiLuJe uninstaller cleans /mnt/us/linkjail/.');
      } catch {
        // Ignore
      }
    } else if (plan.stage === 'cinder-install') {
      await removeEntryIfExists(state.rootHandle, 'extensions/crosspoint/disable_autostart');
      await removeEntryIfExists(state.rootHandle, 'extensions/crosspoint/.remove_on_uninstall');
      const otherBin = device.hardwareGroup === 'kindledx'
        ? 'extensions/crosspoint/bin/crosspoint-kindle3'
        : 'extensions/crosspoint/bin/crosspoint-kindledx';
      await removeEntryIfExists(state.rootHandle, otherBin);
    }

    let bytesDone = 0;
    const totalBytes = Math.max(plan.totalBytes, 1);

    for (let i = 0; i < plan.copies.length; i++) {
      const item = plan.copies[i];
      const url = `./payloads/${item.payloadRel}`;
      $('progress-label').textContent = `Writing & verifying (${i + 1}/${plan.copies.length}): ${item.label}`;
      appendLog(`Copying ${item.destRel} (${formatBytes(item.meta.size)})…`);

      const res = await writeVerifiedPayloadFile(state.rootHandle, url, item.destRel, item.meta);
      bytesDone += res.bytes;

      const pct = Math.min(100, Math.round((bytesDone / totalBytes) * 100));
      $('progress-fill').style.width = `${pct}%`;
      $('progress-pct').textContent = `${pct}%`;
      appendLog(`  OK SHA-256 ${res.sha256.slice(0, 16)}…`);
    }

    $('progress-fill').style.width = '100%';
    $('progress-pct').textContent = '100%';
    $('progress-label').textContent = 'All files written & SHA-256 verified.';

    renderUsbFinishInstructions(plan, device);
  } catch (err) {
    appendLog(`ERROR: ${err.message || String(err)}`);
    $('finish-title').textContent = 'Transfer Interrupted';
    $('finish-subtitle').textContent = 'No system files on your Kindle root partition were modified.';
    const box = $('write-error');
    box.innerHTML = `<strong>Write Error:</strong> ${escapeHtml(err.message || String(err))}`;
    box.classList.remove('hidden');
    $('log-details').open = true;

    $('finish-instructions').classList.remove('hidden');
    $('finish-callout').classList.add('hidden');
    $('kindle-steps-list').innerHTML = '';
  } finally {
    state.busy = false;
  }
}

function renderUsbFinishInstructions(plan, device) {
  const stepsEl = $('kindle-steps-list');
  const callout = $('finish-callout');
  callout.classList.remove('hidden');
  stepsEl.innerHTML = '';

  const addStep = (html) => {
    const li = document.createElement('li');
    li.innerHTML = `<div>${html}</div>`;
    stepsEl.appendChild(li);
  };

  if (plan.stage === 'jailbreak') {
    state.lastStage1DeviceId = device.id;
    $('finish-title').textContent = 'Step 1 Ready — Apply Jailbreak on Kindle';
    $('finish-subtitle').textContent = `Verified ${plan.otaFilename} has been copied to your ${device.shortName}.`;
    callout.innerHTML =
      `<strong>Files Verified!</strong> Complete the quick steps on your Kindle below, then plug it back in for <strong>Step 2 (CinderOS + Parallel Boot)</strong>.`;
    if (plan.expectU006) $('dxg-u006-callout').classList.remove('hidden');

    addStep('<strong>Safely Eject</strong> your Kindle from your computer, then unplug the USB cable.');
    addStep('On your Kindle, press <kbd>Home</kbd> → <kbd>Menu</kbd> → <strong>Settings</strong> → <kbd>Menu</kbd> → <strong>Update Your Kindle</strong> → <strong>OK</strong>.');
    addStep('Wait for your Kindle to finish and reboot (~20–40 seconds).');
    addStep('Plug your Kindle back into USB and click <strong>Continue to Step 2</strong> below.');
    $('btn-continue-stage2').classList.remove('hidden');
  } else if (plan.stage === 'cinder-install') {
    state.returningFromStage1 = false;
    $('finish-title').textContent = 'Ready — Finish Installing CinderOS on Kindle';
    $('finish-subtitle').textContent = `All CinderOS files and ${plan.otaFilename} are SHA-256 verified on your ${device.shortName}.`;
    callout.innerHTML =
      `<strong>Almost Done!</strong> Tap <em>Update Your Kindle</em> below — CinderOS will verify your hardware, enable Parallel Boot, and reboot straight into CinderOS.`;

    addStep('<strong>Safely Eject</strong> your Kindle from your computer, then unplug the USB cable.');
    addStep('On your Kindle, press <kbd>Home</kbd> → <kbd>Menu</kbd> → <strong>Settings</strong> → <kbd>Menu</kbd> → <strong>Update Your Kindle</strong> → <strong>OK</strong>.');
    addStep('Wait ~30 seconds — your Kindle will reboot automatically straight into <strong>CinderOS</strong>.');
    addStep('<strong>Reversible anytime:</strong> Exit to Stock Kindle OS from CinderOS Settings, run <em>Restore Stock Kindle</em> in this installer, or delete <code>extensions/crosspoint/native_boot</code> over USB.');
  } else if (plan.stage === 'cinder-uninstall') {
    state.returningFromStage1 = false;
    $('finish-title').textContent = 'Ready — Restore Stock Kindle OS';
    $('finish-subtitle').textContent = `Parallel Boot is already disabled on USB, and ${plan.otaFilename} is ready to clean rootfs hooks.`;
    callout.innerHTML =
      `<strong>Stock Restore Ready!</strong> Your books (<code>/documents/</code>) and notes (<code>/notes/</code>) were left completely untouched.`;

    addStep('<strong>Safely Eject</strong> your Kindle from your computer, then unplug the USB cable.');
    addStep('If currently in CinderOS, exit to Stock Kindle OS (or reboot — it will now boot straight into Stock Kindle OS automatically).');
    addStep('In Stock Kindle OS, press <kbd>Home</kbd> → <kbd>Menu</kbd> → <strong>Settings</strong> → <kbd>Menu</kbd> → <strong>Update Your Kindle</strong> → <strong>OK</strong>.');
    addStep('Your Kindle will reboot into 100% Stock Amazon Kindle OS.');
  } else if (plan.stage === 'jailbreak-uninstall') {
    $('finish-title').textContent = 'Ready — Remove Jailbreak Key';
    $('finish-subtitle').textContent = `Verified ${plan.otaFilename} has been copied to your ${device.shortName}.`;
    callout.innerHTML =
      `<strong>Jailbreak Uninstaller Ready!</strong> Run <em>Update Your Kindle</em> below to remove the NiLuJe 0.13.N developer key from your Kindle.`;

    addStep('<strong>Safely Eject</strong> your Kindle from your computer, then unplug the USB cable.');
    addStep('On your Kindle, press <kbd>Home</kbd> → <kbd>Menu</kbd> → <strong>Settings</strong> → <kbd>Menu</kbd> → <strong>Update Your Kindle</strong> → <strong>OK</strong>.');
    addStep('Wait for your Kindle to reboot. Your device is now completely restored to factory stock.');
  }

  $('finish-instructions').classList.remove('hidden');
}

function wireEvents() {
  $('ack-checkbox').addEventListener('change', (e) => {
    $('btn-safety-continue').disabled = !e.target.checked || !state.manifest;
  });

  $('btn-safety-continue').addEventListener('click', () => {
    state.returningFromStage1 = false;
    $('stage2-banner').classList.add('hidden');
    $('connect-error').classList.add('hidden');
    $('connect-title').textContent = 'Connect Your Kindle via USB';
    $('connect-subtitle').textContent =
      'Plug your Kindle into this computer with a data-capable USB cable so its storage drive mounts. Then choose how you want to transfer files:';
    setStep(2);
  });

  $('btn-back-safety').addEventListener('click', () => setStep(1));
  $('btn-guided-download').addEventListener('click', enterGuidedDownloadMode);
  $('btn-pick-kindle').addEventListener('click', handlePickKindle);
  $('btn-repick-kindle').addEventListener('click', () => {
    $('connect-error').classList.add('hidden');
    setStep(2);
  });

  $('jb-stock').addEventListener('change', () => {
    state.jailbreakStatus = 'stock';
    state.returningFromStage1 = false;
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
  $('chk-skip-dict').addEventListener('change', updateActionPanel);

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
    if (state.transferMode === 'download') {
      const stage = state.jailbreakStatus === 'stock' ? 'jailbreak' : 'cinder-install';
      await executeGuidedDownload(stage, dev);
      return;
    }
    const adapter = getAdapterForDevice(dev);
    const plan =
      state.jailbreakStatus === 'stock'
        ? adapter.buildJailbreakPlan(dev, state.manifest, {
            useLegacy30to32: state.k3FwBranch === '3.0-3.2',
          })
        : adapter.buildCinderInstallPlan(dev, state.manifest, {
            skipExistingDictionary:
              Boolean(state.inspection && state.inspection.existingCinder.hasDict) &&
              $('chk-skip-dict').checked,
          });
    await executeUsbPlan(plan, dev);
  });

  $('btn-run-uninstall').addEventListener('click', async () => {
    const dev = getSelectedDevice();
    if (!dev || !state.manifest) return;
    if (state.transferMode === 'download') {
      await executeGuidedDownload('cinder-uninstall', dev);
      return;
    }
    const adapter = getAdapterForDevice(dev);
    const plan = adapter.buildCinderUninstallPlan(dev, state.manifest, {
      removeExtensionFiles: $('chk-remove-ext').checked,
    });
    await executeUsbPlan(plan, dev);
  });

  $('btn-run-jb-uninstall').addEventListener('click', async () => {
    const dev = getSelectedDevice();
    if (!dev || !state.manifest) return;
    if (state.transferMode === 'download') {
      await executeGuidedDownload('jailbreak-uninstall', dev);
      return;
    }
    const adapter = getAdapterForDevice(dev);
    const plan = adapter.buildJailbreakUninstallPlan(dev, state.manifest);
    await executeUsbPlan(plan, dev);
  });

  $('btn-continue-stage2').addEventListener('click', () => {
    state.returningFromStage1 = true;
    state.jailbreakStatus = 'jailbroken';
    if (state.transferMode === 'download') {
      enterGuidedDownloadMode();
      return;
    }
    $('stage2-banner').classList.remove('hidden');
    $('connect-error').classList.add('hidden');
    $('connect-title').textContent = 'Step 2 of 2: Reconnect Your Kindle';
    $('connect-subtitle').textContent =
      'Plug your rebooted Kindle back into USB to install CinderOS + Parallel Boot.';
    setStep(2);
  });

  $('btn-finish-another').addEventListener('click', () => {
    state.returningFromStage1 = false;
    $('stage2-banner').classList.add('hidden');
    $('connect-error').classList.add('hidden');
    setStep(2);
  });
}

async function init() {
  if (!isFsAccessSupported()) {
    $('browser-unsupported').classList.remove('hidden');
    $('direct-usb-box').classList.add('hidden');
  }
  wireEvents();
  await loadMetadata();
  $('btn-safety-continue').disabled = !$('ack-checkbox').checked || !state.manifest;
}

init();
