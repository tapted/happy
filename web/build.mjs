import { readFileSync, writeFileSync, mkdirSync } from 'node:fs';
import { dirname, resolve } from 'node:path';
import { fileURLToPath } from 'node:url';
import { gzipSync } from 'node:zlib';
import * as esbuild from 'esbuild';

const __dirname = dirname(fileURLToPath(import.meta.url));
const outArg = process.argv[2] ?? resolve(__dirname, 'dist', 'dashboard.html.gz');
const writeRawHtml = process.argv.includes('--raw');

export async function buildDashboardHtml() {
  const jsResult = await esbuild.build({
    entryPoints: [resolve(__dirname, 'src', 'main.ts')],
    bundle: true,
    minify: true,
    format: 'iife',
    target: 'es2022',
    write: false,
    legalComments: 'none',
  });

  const cssResult = await esbuild.build({
    entryPoints: [resolve(__dirname, 'src', 'styles.css')],
    bundle: true,
    minify: true,
    write: false,
  });

  const jsCode = jsResult.outputFiles[0].text;
  const cssCode = cssResult.outputFiles[0].text;
  const htmlTemplate = readFileSync(resolve(__dirname, 'src', 'index.html'), 'utf8');

  const html = htmlTemplate
    .replace('/*__INLINE_CSS__*/', () => cssCode)
    .replace('/*__INLINE_JS__*/', () => jsCode);

  return { html, jsBytes: Buffer.byteLength(jsCode), cssBytes: Buffer.byteLength(cssCode) };
}

if (resolve(process.argv[1] ?? '') === fileURLToPath(import.meta.url)) {
  const { html, jsBytes, cssBytes } = await buildDashboardHtml();
  const htmlBuf = Buffer.from(html, 'utf8');
  const gzBuf = gzipSync(htmlBuf, { level: 9 });

  mkdirSync(dirname(outArg), { recursive: true });
  writeFileSync(outArg, gzBuf);

  if (writeRawHtml) {
    writeFileSync(outArg.replace(/\.gz$/, ''), htmlBuf);
  }

  console.log(
    `[happy-web] Built ${outArg} (JS: ${jsBytes} B, CSS: ${cssBytes} B, HTML: ${htmlBuf.length} B, gzip: ${gzBuf.length} B)`,
  );
}
