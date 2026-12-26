// Node 24 resolves "node --test tests/" as a directory entry point on Windows.
// The default npm test command still runs each *.test.js in its own process.
import {readdir} from 'node:fs/promises';

const entries = await readdir(new URL('./', import.meta.url));
for (const file of entries.filter(name => name.endsWith('.test.js')).sort()) {
  await import(new URL(file, import.meta.url));
}
