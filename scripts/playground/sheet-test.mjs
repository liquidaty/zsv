#!/usr/bin/env node
// Serve the playground and test `zsv sheet` in its console (playground/index.html) in headless Chromium.
//
//   node scripts/playground/sheet-test.mjs [--serve] [--port N] [playground-dir]
//
// --serve only serves the directory, for trying the playground in a browser. The test loads the
// playwright package from the current directory's node_modules; install it and its Chromium
// there first (npm install playwright && npx playwright install chromium).
// The directory must hold index.html and the emcc build's cli.em.{js,wasm} and zsv_sheet.em.{js,wasm}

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
const WAIT_MS = 15000; // longest any one check waits for what it expects

const args = process.argv.slice(2);
const serveOnly = args.includes('--serve');
const portArg = args.indexOf('--port');
const port = portArg >= 0 ? Number(args[portArg + 1]) : serveOnly ? 8000 : 0;
const root = resolve(args.filter((a, i) => !a.startsWith('--') && args[i - 1] !== '--port')[0] || 'playground');

function serve() {
  const server = createServer(async (req, res) => {
    let path;
    try {
      path = decodeURIComponent(new URL(req.url, 'http://localhost').pathname);
    } catch {
      res.writeHead(400).end();
      return;
    }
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

  const report = (ok, name, detail) => {
    if (ok)
      console.log(`ok   ${name}`);
    else {
      failed++;
      console.log(`FAIL ${name}${detail ? '; ' + detail : ''}`);
    }
  };
  const consoleTail = async () =>
    `the console ends:\n${(await page.evaluate(() => $('body').terminal().get_output())).split('\n').slice(-8).join('\n')}`;
  // Wait until probe(arg), run in the page, returns a truthy value
  async function until(name, probe, arg) {
    const deadline = Date.now() + WAIT_MS;
    while (Date.now() < deadline) {
      if (await page.evaluate(probe, arg))
        return report(true, name);
      await page.waitForTimeout(100);
    }
    report(false, name, await consoleTail());
  }
  // Wait until sheet's screen satisfies predicate(lines, text)
  async function expectScreen(name, predicate) {
    const deadline = Date.now() + WAIT_MS;
    let lines = [];
    while (Date.now() < deadline) {
      lines = await page.evaluate(() => window.zsvSheetPage.screen()).catch(() => []);
      if (predicate(lines, lines.join('\n')))
        return report(true, name);
      await page.waitForTimeout(100);
    }
    report(false, name, `the screen shows:\n${lines.map((l) => '  |' + l).join('\n')}`);
  }
  const keys = async (...seq) => {
    for (const k of seq)
      await (k.length > 1 && /^[A-Z]/.test(k) ? page.keyboard.press(k) : page.keyboard.type(k));
  };
  const command = (text) => keys(text, 'Enter');

  try {
    await page.goto(`${base}/index.html`);
    await page.waitForFunction(() => window.zsvAutocompletionsPopulated === true, null, { timeout: WAIT_MS });
    await page.evaluate((csv) => FS.writeFile('t.csv', csv), testCsv());

    await command('zsv help');
    await until('zsv help lists sheet', () => /\n  sheet +: /.test($('body').terminal().get_output()));
    await command('zsv help sheet');
    await until('zsv help sheet shows its usage', () => /sheet: opens interactive/.test($('body').terminal().get_output()));

    await command('zsv sheet missing.csv');
    await until('an error from sheet reaches the console', (cmd) => !window.zsvSheetPage.running() &&
      /missing\.csv: No such file/.test($('body').terminal().get_output().split(cmd).pop()), 'zsv sheet missing.csv');

    await command('zsv sheet t.csv');
    await expectScreen('zsv sheet opens the file over the console',
      (l, s) => /\bid\b.*\bname\b.*\bcity\b/.test(l[0]) && s.includes('row-1'));
    await keys('G');
    await expectScreen('G moves to the last row', (l, s) => s.includes('row-300'));
    await keys('g', 'g');
    await expectScreen('g g moves to the first row', (l, s) => s.includes('row-1 ') && !s.includes('row-300'));
    await keys('/', 'needle', 'Enter');
    await expectScreen('find reaches row 237', (l, s) => s.includes('needle-237'));
    await keys('f', '東京', 'Enter');
    await expectScreen('filter keeps only the 東京 rows, drawn as wide characters', (l) => {
      const rows = l.filter((x) => /\brow-\d+/.test(x));
      return rows.length > 0 && rows.every((x) => /東京\s+\d+/.test(x)) && !l.some((x) => x.includes('Zürich'));
    });
    await keys('Escape');
    await expectScreen('Escape returns to the file', (l, s) => s.includes('Zürich'));

    const rowsBefore = await page.evaluate(() => window.zsvSheetPage.rows());
    await page.setViewportSize({ width: 700, height: 300 });
    await expectScreen('a smaller window redraws to fit', (l) => {
      const n = l.length;
      return n < rowsBefore && /\bid\b/.test(l[0]) && l.filter((x) => /Zürich|東京/.test(x)).length <= n - 2;
    });

    await command(':w out.csv');
    await expectScreen(':w saves a copy', (l) => /out\.csv/.test(l[l.length - 1]));
    await command(':q');
    await until(':q returns to the console', () => !window.zsvSheetPage.running());
    await until('the saved file is in the console', (csv) =>
      FS.analyzePath('out.csv').exists && FS.readFile('out.csv', { encoding: 'utf8' }) === csv, testCsv());

    await command('zsv sheet out.csv');
    await keys('G'); // typed as sheet starts: reaches it once it reads keys
    await expectScreen('zsv sheet runs again in a new instance, keeping keys typed as it starts',
      (l, s) => /\bid\b/.test(l[0]) && s.includes('row-300'));
    await page.waitForTimeout(500); // the console finishing the command must not take focus back
    await until('keys go to sheet on a second run', () => document.activeElement?.classList.contains('xterm-helper-textarea'));
    await command(':q');
    await until('and returns to the console again', () => !window.zsvSheetPage.running());

    // files outside the working directory, both ways
    await page.evaluate((csv) => { FS.writeFile('/tmp/abs.csv', csv); FS.mkdirTree('sub'); FS.writeFile('sub/s.csv', csv); }, testCsv());
    await command('zsv sheet /tmp/abs.csv');
    await expectScreen('zsv sheet opens a file in /tmp', (l, s) => /\bid\b/.test(l[0]) && s.includes('row-1'));
    await command(':w /tmp/saved.csv');
    await expectScreen(':w saves to /tmp', (l) => /saved\.csv/.test(l[l.length - 1]));
    await command(':q');
    await until('the file saved in /tmp is in the console', (csv) =>
      !window.zsvSheetPage.running() && FS.analyzePath('/tmp/saved.csv').exists &&
      FS.readFile('/tmp/saved.csv', { encoding: 'utf8' }) === csv, testCsv());
    await command('zsv sheet sub/s.csv');
    await expectScreen('zsv sheet opens a file in a subdirectory', (l, s) => /\bid\b/.test(l[0]) && s.includes('row-1'));
    await command(':q');
    await until('and returns to the console', () => !window.zsvSheetPage.running());
    await until('sheet leaves no temp files in the console', () =>
      !FS.readdir('/tmp').some((f) => /^zsv/.test(f)) && !FS.readdir('.').some((f) => /^zsv/.test(f)));

    // help is sheet's own reading of its first argument
    await command('zsv sheet t.csv --help');
    await until('an option after the file goes to sheet', (cmd) => !window.zsvSheetPage.running() &&
      /Unrecognized option: --help/.test($('body').terminal().get_output().split(cmd).pop()), 'zsv sheet t.csv --help');

    // a failure in the page's terminal ends the run with an error rather than a clean exit
    await command('zsv sheet t.csv');
    await expectScreen('zsv sheet opens the file once more', (l, s) => s.includes('row-1'));
    await page.evaluate(() => { sheetTerm.write = () => { throw new Error('injected write failure'); }; });
    await keys('G');
    await until('a failure ends sheet and is reported', (cmd) => !window.zsvSheetPage.running() &&
      /sheet stopped: injected write failure/.test($('body').terminal().get_output().split(cmd).pop()), 'zsv sheet t.csv');
    await page.evaluate(() => { delete sheetTerm.write; });
    errors.splice(0, errors.length, ...errors.filter((e) => !e.includes('injected write failure')));
  } finally {
    await browser.close();
  }
  for (const e of errors)
    report(false, `page error: ${e}`);
  return failed;
}

const server = await serve();
const base = `http://127.0.0.1:${server.address().port}`;
if (serveOnly) {
  console.log(`Serving ${root} at ${base}/ (Ctrl-C to stop)`);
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
