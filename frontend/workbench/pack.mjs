import { createHash } from 'node:crypto';
import { cpSync, mkdirSync, readdirSync, readFileSync, writeFileSync } from 'node:fs';

const dist = new URL('./dist/', import.meta.url);
const index = new URL('index.html', dist);
let html = readFileSync(index, 'utf8');
const app = new URL('app/', dist);
mkdirSync(app, { recursive: true });
cpSync(index, new URL('index.html', app));
cpSync(new URL('assets/', dist), new URL('assets/', app), { recursive: true });
const js = /<script type="module"[^>]* src="\.\/(assets\/[\w.-]+\.js)"><\/script>/g;
const css = /<link rel="stylesheet"[^>]* href="\.\/(assets\/[\w.-]+\.css)">/g;
const script = [...html.matchAll(js)];
const styles = [...html.matchAll(css)];
if (script.length !== 1 || styles.length !== 1) throw new Error('Expected one local script and stylesheet');
const code = readFileSync(new URL(script[0][1], dist), 'utf8').replace(/<\/script/gi, '<\\/script');
const style = readFileSync(new URL(styles[0][1], dist), 'utf8');
if (/<\/style/i.test(style)) throw new Error('Unexpected HTML in stylesheet');
const digest = createHash('sha256').update(code).digest('base64');
const policy = `default-src 'none'; script-src 'sha256-${digest}'; style-src 'unsafe-inline'; img-src data:; base-uri 'none'; form-action 'none'`;
html = html.replace('<meta charset="UTF-8" />', `<meta charset="UTF-8" />\n    <meta http-equiv="Content-Security-Policy" content="${policy}" />`)
  .replace(js, () => `<script type="module">${code}</script>`)
  .replace(css, () => `<style>${style}</style>`);
const output = new URL('host/workbench/', dist);
mkdirSync(output, { recursive: true });
writeFileSync(new URL('index.html', output), html);
const dependencies = ['react', 'react-dom', 'scheduler', 'motion', 'framer-motion', 'motion-dom', 'motion-utils', 'lucide-react', '@tauri-apps/api', 'tailwindcss'];
const notices = dependencies.map(name => {
  const directory = new URL(`node_modules/${name}/`, import.meta.url);
  const files = readdirSync(directory).filter(file => /^(license|notice|copying)([.-]|$)/i.test(file)).sort();
  if (!files.length) throw new Error(`Missing license for ${name}`);
  return `${name}\n\n${files.map(file => readFileSync(new URL(file, directory), 'utf8')).join('\n\n')}\n`;
});
writeFileSync(new URL('THIRD-PARTY-NOTICES.txt', output), notices.join('\n' + '='.repeat(72) + '\n\n'));
