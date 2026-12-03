// Draws the Kindle Keyboard used on the website (website/index.html) into
// every <svg class="device" data-screen="..."> on the page. Keep the shapes
// in step with the hero in website/index.html.
for (const svg of document.querySelectorAll("svg.device")) {
  const screen = svg.dataset.screen;
  let keys = "";
  for (let r = 0; r < 3; r++) for (let c = 0; c < 10; c++) {
    const x = 34 + c * 24.4, y = 438 + r * 22;
    keys += `<rect x="${x}" y="${y}" width="19.5" height="16" rx="3" fill="#26282b"/><rect x="${x + 2}" y="${y + 1}" width="15.5" height="1.2" rx="0.6" fill="#62656a"/>`;
  }
  for (const [x, w] of [[34, 19.5], [58.4, 19.5], [82.8, 19.5], [107.2, 117], [228.6, 19.5], [253, 19.5]]) {
    keys += `<rect x="${x}" y="504" width="${w}" height="16" rx="3" fill="#26282b"/><rect x="${x + 2}" y="505" width="${w - 4}" height="1.2" rx="0.6" fill="#62656a"/>`;
  }
  svg.setAttribute("viewBox", "0 0 360 560");
  svg.innerHTML = `
    <defs>
      <linearGradient id="body" x1="0" y1="0" x2="1" y2="1">
        <stop offset="0" stop-color="#55585d" /><stop offset="1" stop-color="#2c2e31" />
      </linearGradient>
      <clipPath id="screen-clip"><rect x="40" y="42" width="280" height="373" /></clipPath>
    </defs>
    <rect x="8" y="6" width="344" height="548" rx="24" fill="url(#body)" />
    <rect x="8.5" y="6.5" width="343" height="547" rx="23.5" fill="none" stroke="rgba(255,255,255,0.16)" />
    <rect x="9" y="120" width="5" height="96" rx="2" fill="#6a6d72" />
    <rect x="9" y="236" width="5" height="96" rx="2" fill="#6a6d72" />
    <rect x="346" y="120" width="5" height="96" rx="2" fill="#6a6d72" />
    <rect x="346" y="236" width="5" height="96" rx="2" fill="#6a6d72" />
    <rect x="36" y="38" width="288" height="381" rx="3" fill="#1e1f21" />
    <g clip-path="url(#screen-clip)">
      <rect x="40" y="42" width="280" height="373" fill="#fff" />
      <image href="${screen}" x="40" y="42" width="280" height="373" preserveAspectRatio="xMidYMid slice" />
    </g>
    ${keys}
    <rect x="288" y="452" width="40" height="40" rx="6" fill="#26282b" stroke="#5c5f64" />
    <rect x="300" y="464" width="16" height="16" rx="3" fill="#3a3c40" />
    <rect x="288" y="500" width="40" height="14" rx="3" fill="#26282b" stroke="#5c5f64" stroke-width="0.6" />
    <rect x="288" y="434" width="40" height="12" rx="3" fill="#26282b" stroke="#5c5f64" stroke-width="0.6" />`;
}
