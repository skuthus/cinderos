// Device Adapter Registry — routes connected Kindles to their family adapter.
// Structured so Kindle Voyage and future Kindle models can be registered cleanly
// without changing the user-facing web installer flow.

import * as legacyKindle from './legacy-kindle.js';

const ADAPTERS = {
  'legacy-kindle': legacyKindle,
};

export function getAdapterForDevice(device) {
  const adapter = ADAPTERS[device.family];
  if (!adapter) {
    throw new Error(`No installer adapter registered for device family "${device.family}"`);
  }
  return adapter;
}

export async function inspectConnectedKindle(rootHandle, devices) {
  // Currently all supported web-installer targets use the legacy-kindle adapter.
  // Future adapters (e.g. voyage / modern-kindle) can be probed here by volume markers.
  return legacyKindle.inspectLegacyKindle(rootHandle, devices);
}
