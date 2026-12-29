import test from 'node:test';
import assert from 'node:assert/strict';
import fs from 'node:fs';

const version = '2.5.0';
const numericVersion = '2,5,0,0';
const read = relative => fs.readFileSync(new URL(`../../${relative}`, import.meta.url), 'utf8');

test('build and update policy identify the 2.5.0 release', () => {
  assert.equal(read('CMakeLists.txt').match(/project\(halodesk VERSION ([\d.]+)/i)?.[1], version);
  assert.equal(read('core/application_settings/application_settings.h').match(/CurrentVersion\[\] = "([\d.]+)"/)?.[1], version);
});

test('Windows numeric and display resource versions match the new release', () => {
  const resource = read('platform/windows/lume_app.rc');
  assert.equal(resource.match(/FILEVERSION\s+([\d,]+)/)?.[1], numericVersion);
  assert.equal(resource.match(/PRODUCTVERSION\s+([\d,]+)/)?.[1], numericVersion);
  for (const field of ['FileVersion', 'ProductVersion']) {
    assert.equal(resource.match(new RegExp(`VALUE "${field}", "([\\d.]+)"`))?.[1], version + '.0');
  }
});

test('installer and package outputs target the current HaloDesk release', () => {
  const installer = read('packaging/HaloDeskSetup.iss');
  assert.equal(installer.match(/^#define AppVersion "([\d.]+)"/m)?.[1], version);
  assert.ok(installer.includes('OutputBaseFilename "HaloDesk-Setup-" + AppVersion'));
  assert.ok(installer.includes('VersionInfoVersion={#AppVersion}.0'));
  assert.ok(installer.includes('VersionInfoProductVersion={#AppVersion}.0'));
  const script = read('tools/build-installer.ps1');
  assert.equal(script.match(/\[string\]\$Version = '([\d.]+)'/)?.[1], version);
  assert.doesNotMatch(script, /LumeSetup-1\.0\.2\.1/);
});

test('settings, preview and HTTP client identities use the new release', () => {
  for (const relative of [
    'ui/application-settings.js',
    'ui/diagnostics.js',
    'platform/windows/native_home_window.cpp',
    'platform/windows/application_settings/update_transport.cpp',
    'platform/windows/weather/weather_http.cpp',
    'core/weather/weather_provider.cpp',
    'core/weather/weather_location.cpp'
  ]) {
    const source = read(relative);
    assert.ok(source.includes(version), relative);
    assert.doesNotMatch(source, /1\.0\.2\.1|1\.1\.7/, relative);
  }
});
