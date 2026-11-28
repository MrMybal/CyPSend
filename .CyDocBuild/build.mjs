import { copyFile } from 'node:fs/promises';
import { dirname, resolve } from 'node:path';
import { fileURLToPath } from 'node:url';
import { buildSite } from './node_modules/cydoc/tools/build.mjs';

const base = dirname(fileURLToPath(import.meta.url));
const { output } = await buildSite(resolve(base, 'cydoc.config.json'));
// Keep application metadata in an authored template, independently of CyDoc's generic shell.
await copyFile(resolve(base, 'reader.html'), resolve(output, 'Documentation.html'));
