import test from "node:test";
import assert from "node:assert/strict";
import {
  musicDesktopPage,
  validMusicDesktopCommand,
  validMusicDesktopMessage,
  createMusicDesktop,
} from "../music-desktop.js";

const desktopMessage = (fields = {}) => ({
  version: 1,
  type: "music-desktop-state",
  enabled: false,
  running: false,
  stopped: true,
  locked: false,
  material: "liquid-glass",
  width: 360,
  height: 152,
  loadStatus: "loaded",
  error: "",
  smtc: { registered: false, status: "inactive" },
  result: "snapshot",
  saved: false,
  ...fields,
});

test("desktop music commands and host messages validate exact contracts", () => {
  assert.equal(validMusicDesktopCommand("snapshot", {}), true);
  assert.equal(validMusicDesktopCommand("setEnabled", { value: true }), true);
  assert.equal(validMusicDesktopCommand("setMaterial", { value: "acrylic" }), true);
  assert.equal(validMusicDesktopCommand("snapshot", { extra: 1 }), false);
  assert.equal(validMusicDesktopCommand("setEnabled", { value: "true" }), false);
  assert.equal(validMusicDesktopCommand("setMaterial", { value: "solid" }), false);
  assert.equal(validMusicDesktopCommand("login", {}), false);

  assert.equal(validMusicDesktopMessage(desktopMessage()), true);
  assert.equal(validMusicDesktopMessage(desktopMessage({ enabled: true, running: true, stopped: false, smtc: { registered: true, status: "ready" }, result: "applied", saved: true })), true);
  for (const invalid of [
    { version: 2 },
    { material: "solid" },
    { width: 319 },
    { height: 151 },
    { error: "unknown" },
    { smtc: { registered: "true", status: "ready" } },
    { smtc: { registered: true, status: "unknown" } },
    { result: "other" },
    { extra: 1 },
  ]) {
    assert.equal(validMusicDesktopMessage(desktopMessage(invalid)), false, JSON.stringify(invalid));
  }
});

test("desktop music page renders SMTC controls, pending lock and error feedback", () => {
  const html = musicDesktopPage({ enabled: true, running: true, material: "frosted-glass", pending: false, error: "" });
  assert.match(html, /data-settings-scope="music-desktop"/);
  assert.match(html, /id="music-desktop-enabled"[^>]*aria-checked="true"/);
  assert.match(html, /id="music-desktop-material"/);
  assert.doesNotMatch(html, /MusicPlayerBar|data-music-nav="recommendations"/);

  const pending = musicDesktopPage({ enabled: false, running: false, material: "liquid-glass", pending: true, error: "" });
  assert.match(pending, /id="music-desktop-enabled"[^>]*disabled/);

  const errored = musicDesktopPage({ enabled: true, running: false, material: "liquid-glass", pending: false, error: "runtime" });
  assert.match(errored, /role="alert"/);
  assert.match(errored, /桌面音乐组件操作失败/);
});

test("desktop music controller serializes pending changes, ignores invalid messages and handles disconnect", () => {
  const sent = [], errors = [];
  let online = true;
  const controller = createMusicDesktop({
    send: (action, fields) => {
      if (!online) return false;
      sent.push([action, fields]);
      return true;
    },
    onError: error => errors.push(error),
  });
  assert.equal(controller.setEnabled(true), true);
  assert.equal(controller.state.pending, true);
  assert.equal(controller.setMaterial("acrylic"), false, "pending mutation blocks overlapping change");
  assert.equal(controller.receive(desktopMessage({ width: 100 })), false, "invalid message is rejected");
  assert.equal(controller.state.pending, true);
  assert.equal(controller.receive(desktopMessage({ enabled: true, running: true, stopped: false, result: "applied", saved: true })), true);
  assert.equal(controller.state.pending, false);
  assert.equal(controller.state.enabled, true);

  online = false;
  assert.equal(controller.setMaterial("frosted-glass"), false);
  assert.equal(controller.state.pending, false);
  assert.equal(controller.state.error, "unavailable");
  assert.deepEqual(errors, ["unavailable"]);

  controller.dispose();
  assert.equal(controller.load(), false);
  assert.equal(controller.receive(desktopMessage()), false);
});
