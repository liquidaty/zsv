#!/usr/bin/env node
// Serve the playground and test its sheet page (playground/sheet.html) in headless Chromium.
//
//   node scripts/playground/sheet-test.mjs [--serve] [--port N] [playground-dir]
//
// --serve only serves the directory, for trying the page in a browser. The test loads the
// playwright package from the current directory's node_modules; install it and its Chromium
// there first (npm install playwright && npx playwright install chromium).
// The directory must hold sheet.html and the emcc build's zsv_sheet.em.js and zsv_sheet.em.wasm

import { createServer } from 'node:http';
import { createRequire } from 'node:module';
import { readFile } from 'node:fs/promises';
import { extname, resolve, sep } from 'node:path';

const MIME = {
  '.html': 'text/html; charset=utf-8',
  '.js': 'text/javascript; charset=utf-8',
  '.mjs': 'text/javascript; charset=utf-8',
  '.wasm': 'application/wasm',
  '.css': 'text/css; charset=utf-8',
  '.ico': 'image/x-icon',
  '.csv': 'text/csv; charset=utf-8',
};
const WAIT_MS = 15000; // longest any one check waits for the screen to show what it expects

const args = process.argv.slice(2);
const serveOnly = args.includes('--serve');
const portArg = args.indexOf('--port');
const port = portArg >= 0 ? Number(args[portArg + 1]) : serveOnly ? 8000 : 0;
const root = resolve(args.filter((a, i) => !a.startsWith('--') && args[i - 1] !== '--port')[0] || 'playground');

function serve() {
  const server = createServer(async (req, res) => {
    const path = decodeURIComponent(new URL(req.url, 'http://localhost').pathname);
    const file = resolve(root, '.' + (path.endsWith('/') ? path + 'index.html' : path));
    if (file !== root && !file.startsWith(root + sep)) {
      res.writeHead(403).end();
      return;
    }
    try {
      const body = await readFile(file);
      res.writeHead(200, { 'Content-Type': MIME[extname(file)] || 'application/octet-stream' }).end(body);
    } catch {
      res.writeHead(404).end();
    }
  });
  return new Promise((ok) => server.listen(port, '127.0.0.1', () => ok(server)));
}

// 300 rows: row-N in every row, a find target in row 237, and the wide name 東京 in every 10th row
function testCsv() {
  const lines = ['id,name,city,amount'];
  for (let i = 1; i <= 300; i++)
    lines.push([i, i === 237 ? 'needle-237' : `row-${i}`, i % 10 === 0 ? '東京' : 'Zürich', i * 3].join(','));
  return lines.join('\n') + '\n';
}

async function test(base) {
  const { chromium } = createRequire(resolve('package.json'))('playwright'); // from the current directory
  const browser = await chromium.launch();
  const page = await browser.newPage({ viewport: { width: 1000, height: 600 } });
  const errors = [];
  page.on('pageerror', (e) => errors.push(String(e)));
  let failed = 0;

  const screen = () => page.evaluate(() => window.zsvSheetPage.screen());
  async function expect(name, predicate) {
    const deadline = Date.now() + WAIT_MS;
    let lines;
    while (Date.now() < deadline) {
      lines = await screen();
      if (predicate(lines, lines.join('\n'))) {
        console.log(`ok   ${name}`);
        return;
      }
      await page.waitForTimeout(100);
    }
    failed++;
    console.log(`FAIL ${name}; the screen shows:\n${lines.map((l) => '  |' + l).join('\n')}`);
  }
  const keys = async (...seq) => {
    for (const k of seq)
      await (k.length > 1 && /^[A-Z]/.test(k) ? page.keyboard.press(k) : page.keyboard.type(k));
  };

  try {
    await page.goto(`${base}/sheet.html`);
    await page.waitForFunction(() => window.zsvSheetPage && typeof createZsvSheet === 'function');
    await page.evaluate((csv) => window.zsvSheetPage.run('t.csv', new TextEncoder().encode(csv)), testCsv());

    await expect('opens the file', (l, s) => /\bid\b.*\bname\b.*\bcity\b/.test(l[0]) && s.includes('row-1'));
    await keys('G');
    await expect('G moves to the last row', (l, s) => s.includes('row-300'));
    await keys('g', 'g');
    await expect('g g moves to the first row', (l, s) => s.includes('row-1 ') && !s.includes('row-300'));
    await keys('/', 'needle', 'Enter');
    await expect('find reaches row 237', (l, s) => s.includes('needle-237'));
    await keys('f', '東京', 'Enter');
    await expect('filter keeps only the 東京 rows, drawn as wide characters', (l) => {
      const rows = l.filter((x) => /\brow-\d+/.test(x));
      return rows.length > 0 && rows.every((x) => /東京\s+\d+/.test(x)) && !l.some((x) => x.includes('Zürich'));
    });
    await keys('Escape');
    await expect('Escape returns to the file', (l, s) => s.includes('Zürich'));

    const rowsBefore = await page.evaluate(() => window.zsvSheetPage.term.rows);
    await page.setViewportSize({ width: 700, height: 300 });
    await expect('a smaller window redraws to fit', (l) => {
      const n = l.length;
      return n < rowsBefore && /\bid\b/.test(l[0]) && l.filter((x) => /Zürich|東京/.test(x)).length <= n - 2;
    });

    await keys(':q', 'Enter');
    await expect(':q ends sheet', (l, s) => s.includes('sheet exited'));
    await keys('Enter');
    await expect('Enter reopens the file in a new instance', (l, s) => /\bid\b/.test(l[0]) && s.includes('row-1'));
  } finally {
    await browser.close();
  }
  for (const e of errors) {
    failed++;
    console.log(`FAIL page error: ${e}`);
  }
  return failed;
}

const server = await serve();
const base = `http://127.0.0.1:${server.address().port}`;
if (serveOnly) {
  console.log(`Serving ${root} at ${base}/sheet.html (Ctrl-C to stop)`);
} else {
  let failed = 1;
  try {
    failed = await test(base);
  } finally {
    server.close();
  }
  console.log(failed ? `${failed} check(s) failed` : 'all checks passed');
  process.exit(failed ? 1 : 0);
}
