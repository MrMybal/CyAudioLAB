import { copyFile, readFile, writeFile } from 'node:fs/promises';
import { fileURLToPath } from 'node:url';

const workspace = new URL('../', import.meta.url);
const output = new URL('../Documentation/DocData/', workspace);
// Preserve the official classic-script bootstrap with application-owned metadata.
await copyFile(new URL('reader.html', workspace), new URL('../Documentation/Documentation.html', workspace));
// Keep the application-specific agent guide across generated CyDoc exports.
await copyFile(new URL('DocAI.md', workspace), new URL('../Documentation/DocAI.md', workspace));
await copyFile(new URL('vendor/CyDoc-LICENSE.txt', workspace), new URL('CyDoc-LICENSE.txt', output));
const dependencies = [['marked', 'LICENSE.md'], ['prismjs', 'LICENSE'], ['esbuild', 'LICENSE.md']];
const notices = await Promise.all(dependencies.map(async ([name, license]) => {
  const base = new URL(`node_modules/${name}/`, workspace);
  const { version } = JSON.parse(await readFile(new URL('package.json', base), 'utf8'));
  return `${name} ${version}\n${await readFile(new URL(license, base), 'utf8')}`;
}));
await writeFile(new URL('THIRD-PARTY-NOTICES.txt', output), notices.join('\n\n---\n\n'));
console.log(`Documentation notices written to ${fileURLToPath(output)}`);
