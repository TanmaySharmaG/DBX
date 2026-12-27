import { createHash, timingSafeEqual } from 'node:crypto';

const loopbacks = new Set(['localhost', '127.0.0.1', '[::1]']);
function reject(status, message) { throw Object.assign(new Error(message), { status }); }
const digest = value => createHash('sha256').update(value).digest();

export function readDeploymentConfig(env = process.env) {
  const host = env.DBX_HOST || (env.RAILWAY_ENVIRONMENT_ID ? '0.0.0.0' : '127.0.0.1');
  const port = Number(env.PORT || 3001);
  if (!Number.isInteger(port) || port < 1 || port > 65535) throw new Error('PORT must be an integer between 1 and 65535.');
  const hosted = !['127.0.0.1', 'localhost', '::1'].includes(host);
  const username = env.DBX_AUTH_USER || 'dbx';
  const password = env.DBX_AUTH_PASSWORD || '';
  if (!/^[A-Za-z0-9_.-]{1,64}$/.test(username)) throw new Error('DBX_AUTH_USER must contain only letters, numbers, underscores, dots or hyphens (1–64 characters).');
  if (hosted && password.length < 16) throw new Error('Hosted access requires DBX_AUTH_PASSWORD with at least 16 characters. Set it in Railway Variables, never in Git.');
  let publicUrl = env.DBX_PUBLIC_URL || (env.RAILWAY_PUBLIC_DOMAIN ? `https://${env.RAILWAY_PUBLIC_DOMAIN}` : '');
  let publicHost = '';
  if (publicUrl) {
    let parsed; try { parsed = new URL(publicUrl); } catch { throw new Error('DBX_PUBLIC_URL must be a valid HTTPS origin.'); }
    if (parsed.protocol !== 'https:' || parsed.username || parsed.password || parsed.pathname !== '/' || parsed.search || parsed.hash) throw new Error('DBX_PUBLIC_URL must be an HTTPS origin, such as https://dbx.up.railway.app, without a path or credentials.');
    publicUrl = parsed.origin; publicHost = parsed.host;
  }
  return { host, port, hosted, username, password, publicUrl, publicHost, authDigest: password ? digest(`${username}\0${password}`) : null };
}

export function checkRequestOrigin(req, config) {
  const rawHost = req.headers.host;
  if (!rawHost || /[\s/@\\?#]/.test(rawHost)) reject(403, 'Invalid request host.');
  let parsed; try { parsed = new URL(`https://${rawHost}`); } catch { reject(403, 'Invalid request host.'); }
  const local = loopbacks.has(parsed.hostname);
  if (!local && (!config.hosted || !config.publicHost || parsed.host !== config.publicHost)) reject(403, config.hosted ? 'Host is not configured. Generate a Railway domain and redeploy, or set DBX_PUBLIC_URL.' : 'Localhost access only.');
  const origin = req.headers.origin;
  if (origin) {
    let url; try { url = new URL(origin); } catch { reject(400, 'Invalid origin.'); }
    const localOrigin = local && ['http:', 'https:'].includes(url.protocol) && loopbacks.has(url.hostname) && (url.origin === new URL(`${url.protocol}//${rawHost}`).origin || [String(config.port), '5173'].includes(url.port));
    const publicOrigin = !local && config.hosted && url.origin === config.publicUrl;
    if (!localOrigin && !publicOrigin) reject(403, 'Origin is not allowed.');
  }
  if (req.headers['sec-fetch-site'] === 'cross-site') reject(403, 'Cross-site requests are not allowed.');
  return { local };
}

export function authorize(req, res, config) {
  if (!config.authDigest) return true;
  const header = req.headers.authorization || '';
  let valid = false;
  if (/^Basic [A-Za-z0-9+/]+={0,2}$/i.test(header) && header.length <= 8192) {
    const decoded = Buffer.from(header.slice(6), 'base64').toString('utf8');
    const colon = decoded.indexOf(':');
    if (colon >= 0) valid = timingSafeEqual(digest(`${decoded.slice(0, colon)}\0${decoded.slice(colon + 1)}`), config.authDigest);
  }
  if (valid) return true;
  res.writeHead(401, { 'WWW-Authenticate': 'Basic realm="DBX workspace", charset="UTF-8"', 'Content-Type': 'application/json; charset=utf-8', 'Cache-Control': 'no-store', 'X-Content-Type-Options': 'nosniff' });
  res.end(JSON.stringify({ error: 'Sign in with the DBX username and password configured on the server.' }));
  return false;
}

export function deploymentInfo(config, requestHost = `127.0.0.1:${config.port}`) {
  return { mode: config.hosted ? 'hosted' : 'local', publicUrl: config.publicUrl || `http://${requestHost}`, passwordProtected: !!config.authDigest, storagePath: config.hosted ? '/data/dbx.pages + dbx.wal' : './data/dbx.pages + dbx.wal' };
}
