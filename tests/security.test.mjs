import { test } from 'node:test';
import assert from 'node:assert/strict';
import { authorize, checkRequestOrigin, deploymentInfo, readDeploymentConfig } from '../server/security.mjs';

const password = 'fixture-only-password-12345';
const config = readDeploymentConfig({ DBX_HOST: '0.0.0.0', PORT: '8080', RAILWAY_PUBLIC_DOMAIN: 'dbx-test.up.railway.app', DBX_AUTH_PASSWORD: password });
const request = (headers = {}) => ({ headers: { host: 'dbx-test.up.railway.app', ...headers } });

test('hosted startup fails closed without a sufficiently long password', () => {
  assert.throws(() => readDeploymentConfig({ DBX_HOST: '0.0.0.0' }), /at least 16/);
  assert.throws(() => readDeploymentConfig({ RAILWAY_ENVIRONMENT_ID: 'test', DBX_AUTH_PASSWORD: 'short' }), /at least 16/);
  assert.throws(() => readDeploymentConfig({ PORT: 'invalid' }), /PORT/);
  assert.throws(() => readDeploymentConfig({ DBX_PUBLIC_URL: 'http://plain.example' }), /HTTPS/);
  assert.throws(() => readDeploymentConfig({ DBX_PUBLIC_URL: 'https://example.com/path' }), /HTTPS/);
  assert.throws(() => readDeploymentConfig({ DBX_AUTH_USER: 'user:bad' }), /DBX_AUTH_USER/);
});

test('local mode keeps loopback access and refuses public hosts', () => {
  const local = readDeploymentConfig({});
  assert.equal(local.host, '127.0.0.1'); assert.equal(local.authDigest, null);
  assert.deepEqual(checkRequestOrigin(request({ host: '127.0.0.1:3001', origin: 'http://127.0.0.1:5173' }), local), { local: true });
  assert.deepEqual(checkRequestOrigin(request({ host: '127.0.0.1:3002', origin: 'http://127.0.0.1:3002' }), local), { local: true });
  assert.throws(() => checkRequestOrigin(request({ host: '127.0.0.1:3002', origin: 'http://127.0.0.1:9999' }), local), /Origin/);
  assert.throws(() => checkRequestOrigin(request(), local), /Localhost/);
});

test('hosted origins and hosts match the configured domain exactly', () => {
  assert.deepEqual(checkRequestOrigin(request({ origin: 'https://dbx-test.up.railway.app' }), config), { local: false });
  assert.throws(() => checkRequestOrigin(request({ origin: 'https://attacker.example' }), config), /Origin/);
  assert.throws(() => checkRequestOrigin(request({ host: 'attacker.example' }), config), /Host/);
  assert.throws(() => checkRequestOrigin(request({ host: 'dbx-test.up.railway.app.evil.example' }), config), /Host/);
  assert.throws(() => checkRequestOrigin(request({ host: 'attacker.example', 'x-forwarded-host': config.publicHost }), config), /Host/);
  assert.throws(() => checkRequestOrigin(request({ host: 'user@dbx-test.up.railway.app' }), config), /Invalid/);
  assert.throws(() => checkRequestOrigin(request({ 'sec-fetch-site': 'cross-site' }), config), /Cross-site/);
});

test('all protected requests need matching Basic credentials and public metadata omits secrets', () => {
  function response() { return { status: 0, headers: {}, body: '', writeHead(status, headers) { this.status = status; this.headers = headers; }, end(body) { this.body = body; } }; }
  const missing = response(); assert.equal(authorize(request(), missing, config), false); assert.equal(missing.status, 401); assert.match(missing.headers['WWW-Authenticate'], /Basic/);
  const wrong = response(); assert.equal(authorize(request({ authorization: 'Basic ' + Buffer.from('dbx:wrong').toString('base64') }), wrong, config), false);
  const correct = response(); assert.equal(authorize(request({ authorization: 'Basic ' + Buffer.from(`dbx:${password}`).toString('base64') }), correct, config), true);
  for (const header of ['Bearer secret', 'Basic !!!', 'Basic ZGJ4', '']) assert.equal(authorize(request({ authorization: header }), response(), config), false);
  const metadata = deploymentInfo(config); assert.equal(metadata.mode, 'hosted'); assert.equal(metadata.passwordProtected, true); assert.equal(metadata.publicUrl, 'https://dbx-test.up.railway.app'); assert.equal(JSON.stringify(metadata).includes(password), false); assert.equal('authDigest' in metadata, false);
});
