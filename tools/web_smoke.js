// Opens each web sample in headless Chromium and checks that it really runs:
// no page errors, the game logs that it started, and the canvas is drawn.
// Optionally saves a screenshot of each one.
//
//   cmake --preset web && cmake --build --preset web
//   npm install --no-save playwright@1.63.0 && npx playwright install chromium
//   node tools/web_smoke.js build/web [--screenshots DIR]
//
// The build folder is served over HTTP on a free port for the duration.
const http = require('http');
const fs = require('fs');
const path = require('path');
const { chromium } = require('playwright');

const SAMPLES = ['platformer', 'fps', 'crpg', 'rts', 'racing', 'minigame', 'fluids'];
const TYPES = {
  '.html': 'text/html', '.js': 'text/javascript', '.wasm': 'application/wasm',
  '.data': 'application/octet-stream',
};

function serve(root) {
  const server = http.createServer((req, res) => {
    const file = path.join(root, decodeURIComponent(new URL(req.url, 'http://x').pathname));
    if (!file.startsWith(root) || !fs.existsSync(file) || fs.statSync(file).isDirectory()) {
      res.writeHead(404).end();
      return;
    }
    res.writeHead(200, { 'Content-Type': TYPES[path.extname(file)] || 'application/octet-stream' });
    fs.createReadStream(file).pipe(res);
  });
  return new Promise(resolve => server.listen(0, '127.0.0.1', () => resolve(server)));
}

async function main() {
  const args = process.argv.slice(2);
  if (args.length < 1) {
    console.error('usage: node tools/web_smoke.js BUILD_DIR [--screenshots DIR]');
    process.exit(2);
  }
  const root = path.resolve(args[0], 'apps');
  const shotIndex = args.indexOf('--screenshots');
  const shotDir = shotIndex >= 0 ? path.resolve(args[shotIndex + 1]) : null;
  if (shotDir) fs.mkdirSync(shotDir, { recursive: true });

  const server = await serve(root);
  const port = server.address().port;
  // SwiftShader gives headless Chromium a software WebGL, like a machine without a GPU.
  const browser = await chromium.launch({
    args: ['--use-angle=swiftshader', '--enable-unsafe-swiftshader', '--ignore-gpu-blocklist'],
  });
  let failures = 0;
  for (const name of SAMPLES) {
    const page = await browser.newPage({ viewport: { width: 1280, height: 720 } });
    const problems = [];
    let started = false;
    page.on('pageerror', e => problems.push('page error: ' + e.message));
    page.on('console', m => {
      const text = m.text();
      if (text.includes('[splitter error]')) problems.push(text);
      if (text.includes('started from')) started = true;
    });
    await page.goto(`http://127.0.0.1:${port}/${name}/splitter_${name}.html`);
    // Chromium sends the game a mouse position of (0, 0) until the pointer
    // moves, which would make the RTS camera edge-scroll; park it mid-screen.
    await page.mouse.move(640, 360);
    await page.waitForTimeout(4000);

    // A blank canvas would be a single colour; a drawn scene has many. WebGL
    // clears its buffer after each frame, so count colours in a screenshot.
    const shot = await page.screenshot();
    const colours = await page.evaluate(async png => {
      const img = new Image();
      img.src = 'data:image/png;base64,' + png;
      await img.decode();
      const copy = document.createElement('canvas');
      copy.width = 64;
      copy.height = 36;
      const ctx = copy.getContext('2d');
      ctx.drawImage(img, 0, 0, 64, 36);
      const data = ctx.getImageData(0, 0, 64, 36).data;
      const seen = new Set();
      for (let i = 0; i < data.length; i += 4) seen.add((data[i] << 16) | (data[i + 1] << 8) | data[i + 2]);
      return seen.size;
    }, shot.toString('base64'));
    if (!started) problems.push('the game never logged that it started');
    if (colours < 4) problems.push(`the canvas looks blank (${colours} colours)`);
    if (shotDir) fs.writeFileSync(path.join(shotDir, `web-${name}.png`), shot);

    console.log(`${problems.length ? 'FAIL' : 'ok  '} ${name}`);
    for (const p of problems) console.log('     ' + p);
    failures += problems.length ? 1 : 0;
    await page.close();
  }
  await browser.close();
  server.close();
  process.exit(failures ? 1 : 0);
}

main().catch(e => {
  console.error(e);
  process.exit(1);
});
