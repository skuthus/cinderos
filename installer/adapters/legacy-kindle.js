// Legacy Kindle Adapter: Kindle Keyboard 3 (B008/B006/B00A) & Kindle DX Graphite (B009)

import {
  dirExists,
  fileExists,
  findStaleRootUpdateFiles,
  listRootEntries,
  readTextFile,
  testRootWritable,
} from '../fs-client.js';

const SHARED_EXTENSION_FILES = [
  'config.xml',
  'menu.json',
  'bin/launch.sh',
  'bin/native-boot.sh',
  'bin/autostart-ctl.sh',
  'books/Welcome to CinderOS.epub',
];

const PRELOADED_FONTS = [
  'Bitter-TTF/Bitter-Regular.ttf',
  'Bitter-TTF/Bitter-Bold.ttf',
  'Bitter-TTF/Bitter-Italic.ttf',
  'Bitter-TTF/Bitter-BoldItalic.ttf',
  'Literata-TTF/Literata-Regular.ttf',
  'Literata-TTF/Literata-Bold.ttf',
  'Literata-TTF/Literata-Italic.ttf',
  'Literata-TTF/Literata-BoldItalic.ttf',
  'SourceSerif4-TTF/SourceSerif4-Regular.ttf',
  'SourceSerif4-TTF/SourceSerif4-Bold.ttf',
  'SourceSerif4-TTF/SourceSerif4-Italic.ttf',
  'SourceSerif4-TTF/SourceSerif4-BoldItalic.ttf',
  'Lexend-TTF/Lexend-Regular.ttf',
  'Lexend-TTF/Lexend-Bold.ttf',
];

const WORDNET_FILES = [
  'wordnet.dict.dz',
  'wordnet.idx',
  'wordnet.ifo',
  'wordnet.qidx',
];

function parseFirmwareVersion(versionText) {
  if (!versionText) return { raw: null, major: null, minor: null, patch: null, display: null };
  // Examples:
  // "Kindle 3.4.3 (~~otaVersion~~)" or "Kindle 2.5.8 (555370010)" or "3.4.2"
  const m = versionText.match(/(\d+)\.(\d+)(?:\.(\d+))?/);
  if (!m) return { raw: versionText.trim(), major: null, minor: null, patch: null, display: versionText.trim() };
  const major = parseInt(m[1], 10);
  const minor = parseInt(m[2], 10);
  const patch = m[3] !== undefined ? parseInt(m[3], 10) : 0;
  return {
    raw: versionText.trim(),
    major,
    minor,
    patch,
    display: m[3] !== undefined ? `${major}.${minor}.${patch}` : `${major}.${minor}`,
  };
}

function detectSerialPrefixFromText(text, devices) {
  if (!text) return null;
  const upper = text.toUpperCase();
  for (const dev of devices) {
    if (upper.includes(dev.serialPrefix)) {
      return dev.serialPrefix;
    }
  }
  return null;
}

export function isLegacy30to32Firmware(fw) {
  if (!fw || fw.major !== 3) return false;
  if (fw.minor < 2) return true; // 3.0.x, 3.1.x
  if (fw.minor === 2 && fw.patch === 0) return true; // 3.2
  return false; // 3.2.1+
}

export async function inspectLegacyKindle(rootHandle, devices) {
  const { dirs, files } = await listRootEntries(rootHandle);

  // 1. Validate Kindle USB volume
  const hasSystem = dirs.has('system');
  const hasDocuments = dirs.has('documents');
  const isKindleVolume = hasSystem && hasDocuments;

  // 2. Check writability
  const isWritable = await testRootWritable(rootHandle);

  // 3. Scan for stale root .bin / .partial files
  const staleRootFiles = findStaleRootUpdateFiles(files);

  // 4. Read system/version.txt (if exposed on this Kindle)
  const versionText = await readTextFile(rootHandle, 'system/version.txt');
  const firmware = parseFirmwareVersion(versionText);

  // Try to infer serial prefix from common USB text metadata (often absent on stock K3/DXG)
  let detectedPrefix = detectSerialPrefixFromText(versionText, devices);
  if (!detectedPrefix) {
    const devInfo = await readTextFile(rootHandle, 'system/com.amazon.ebook.booklet.reader/reader.pref');
    detectedPrefix = detectSerialPrefixFromText(devInfo, devices);
  }

  // Fallback hint from firmware major version or existing CinderOS binary
  const hasK3Bin = await fileExists(rootHandle, 'extensions/crosspoint/bin/crosspoint-kindle3');
  const hasDxBin = await fileExists(rootHandle, 'extensions/crosspoint/bin/crosspoint-kindledx');
  if (!detectedPrefix && (firmware.major === 2 || hasDxBin)) {
    detectedPrefix = 'B009';
  }

  // 5. Detect jailbreak indicators on /mnt/us
  const jbIndicators = [];
  if (dirs.has('linkjail')) jbIndicators.push('linkjail/');
  if (dirs.has('extensions')) jbIndicators.push('extensions/');
  if (dirs.has('mkk') || (await dirExists(rootHandle, 'developer'))) jbIndicators.push('mkk/developer/');
  if (dirs.has('usbnet')) jbIndicators.push('usbnet/');
  if (dirs.has('linkss')) jbIndicators.push('linkss/');
  if (dirs.has('linkfonts')) jbIndicators.push('linkfonts/');
  const jailbreakDetected = jbIndicators.length > 0;

  // 6. Detect existing CinderOS / CrossPoint installation
  const hasExtension = await dirExists(rootHandle, 'extensions/crosspoint');
  const hasNativeBoot = await fileExists(rootHandle, 'extensions/crosspoint/native_boot');
  const hasDisableFlag = await fileExists(rootHandle, 'extensions/crosspoint/disable_autostart');
  const hasFonts = await dirExists(rootHandle, 'fonts/Bitter-TTF');
  const hasDict = await fileExists(rootHandle, 'dictionaries/WordNet-English/wordnet.idx');

  return {
    volumeName: rootHandle.name || 'Kindle',
    isKindleVolume,
    hasSystem,
    hasDocuments,
    isWritable,
    staleRootFiles,
    firmware,
    detectedPrefix,
    detectedDevice: devices.find((d) => d.serialPrefix === detectedPrefix) || null,
    jailbreakDetected,
    jbIndicators,
    existingCinder: {
      installed: hasExtension && (hasK3Bin || hasDxBin),
      nativeBootEnabled: hasNativeBoot && !hasDisableFlag,
      hasDisableFlag,
      hasK3Bin,
      hasDxBin,
      hasFonts,
      hasDict,
    },
  };
}

export function buildJailbreakPlan(device, manifest, options = {}) {
  const useLegacy30to32 = Boolean(options.useLegacy30to32 && device.jailbreak.legacy30to32InstallOta);
  const payloadRel = useLegacy30to32
    ? device.jailbreak.legacy30to32InstallOta
    : device.jailbreak.defaultInstallOta;
  const filename = payloadRel.split('/').pop();
  const meta = manifest.files[payloadRel];
  if (!meta) {
    throw new Error(`Manifest missing jailbreak payload: ${payloadRel}`);
  }
  return {
    stage: 'jailbreak',
    otaFilename: filename,
    expectU006: Boolean(device.jailbreak.expectU006),
    copies: [
      {
        payloadRel,
        destRel: filename,
        label: `NiLuJe 0.13.N Jailbreak (${device.shortName})`,
        meta,
      },
    ],
    totalBytes: meta.size,
  };
}

export function buildCinderInstallPlan(device, manifest, options = {}) {
  const copies = [];
  const add = (payloadRel, destRel, label) => {
    const meta = manifest.files[payloadRel];
    if (!meta) {
      throw new Error(`Manifest missing payload: ${payloadRel}`);
    }
    copies.push({ payloadRel, destRel, label, meta });
  };

  // 1. Extension runtime scripts & KUAL metadata
  for (const rel of SHARED_EXTENSION_FILES) {
    add(`shared/extension/${rel}`, `extensions/crosspoint/${rel}`, `Runtime: ${rel}`);
  }

  // 2. Device binary + MD5 checksum for on-device precheck rail
  add(device.binaryPayload, device.binaryDest, `CinderOS binary (${device.shortName})`);
  add(device.binaryMd5Payload, 'extensions/crosspoint/bin/cinder-payload.md5', 'On-device MD5 verification file');

  // 2b. Default CinderOS vortex sleep screen artwork
  const sleepBmp = device.hardwareGroup === 'kindledx'
    ? 'cinder-default-dxg.bmp'
    : 'cinder-default-k3.bmp';
  add(
    `shared/extension/sleep/${sleepBmp}`,
    `extensions/crosspoint/sleep/${sleepBmp}`,
    `Default lock screen (${sleepBmp})`
  );

  // 3. Preloaded editorial fonts (Bitter, Literata, Source Serif 4, Lexend)
  for (const fontRel of PRELOADED_FONTS) {
    add(`shared/fonts/${fontRel}`, `fonts/${fontRel}`, `Font: ${fontRel}`);
  }

  // 4. Bundled WordNet 3.1 English dictionary (optional skip if already installed & user keeps it)
  if (!options.skipExistingDictionary) {
    for (const df of WORDNET_FILES) {
      add(
        `shared/dictionaries/WordNet-English/${df}`,
        `dictionaries/WordNet-English/${df}`,
        `Dictionary: ${df}`
      );
    }
  }

  // 5. Signed CinderOS OTA v1 installer .bin at Kindle USB root
  const otaFilename = device.cinderInstallOta.split('/').pop();
  add(device.cinderInstallOta, otaFilename, `Signed Parallel Boot Installer (${otaFilename})`);

  const totalBytes = copies.reduce((sum, item) => sum + item.meta.size, 0);
  return {
    stage: 'cinder-install',
    otaFilename,
    copies,
    totalBytes,
  };
}

export function buildCinderUninstallPlan(device, manifest, options = {}) {
  const payloadRel = device.cinderUninstallOta;
  const otaFilename = payloadRel.split('/').pop();
  const meta = manifest.files[payloadRel];
  if (!meta) {
    throw new Error(`Manifest missing uninstall payload: ${payloadRel}`);
  }
  return {
    stage: 'cinder-uninstall',
    otaFilename,
    removeExtensionFiles: Boolean(options.removeExtensionFiles),
    copies: [
      {
        payloadRel,
        destRel: otaFilename,
        label: `Signed CinderOS Uninstaller (${otaFilename})`,
        meta,
      },
    ],
    totalBytes: meta.size,
  };
}

export function buildJailbreakUninstallPlan(device, manifest) {
  const payloadRel = device.jailbreak.uninstallOta;
  const otaFilename = payloadRel.split('/').pop();
  const meta = manifest.files[payloadRel];
  if (!meta) {
    throw new Error(`Manifest missing jailbreak uninstall payload: ${payloadRel}`);
  }
  return {
    stage: 'jailbreak-uninstall',
    otaFilename,
    copies: [
      {
        payloadRel,
        destRel: otaFilename,
        label: `NiLuJe 0.13.N Jailbreak Uninstaller (${otaFilename})`,
        meta,
      },
    ],
    totalBytes: meta.size,
  };
}
