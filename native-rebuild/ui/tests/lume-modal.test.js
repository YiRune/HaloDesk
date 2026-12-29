import test from "node:test";
import assert from "node:assert/strict";
import {existsSync, readFileSync} from "node:fs";
import {fileURLToPath} from "node:url";

const moduleUrl = new URL("../lume-modal.js", import.meta.url);

test("Lume modal controller exposes update dialogs without MessageBox", async () => {
  assert.equal(existsSync(moduleUrl), true, "需要独立 lume-modal.js");
  const source = await import(moduleUrl);
  assert.equal(typeof source.createLumeModalController, "function");
  assert.doesNotMatch(readFileSync(fileURLToPath(moduleUrl), "utf8"), /\bMessageBox\b/);
});
