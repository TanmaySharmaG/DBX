# Deploy DBX on Railway

The project is prepared to host the complete React website, Node API and real C++ engine in **one Railway service**. Localhost still works with `npm.cmd start`, without a password by default.

## 1. Upload the updated files to GitHub

In GitHub Desktop, select this repository. Review the changed files, enter `Prepare DBX for Railway` in Summary, commit, then click **Push origin**. If this is the first upload, use **Publish repository** instead.

Include `Dockerfile`, `.dockerignore`, `.env.example`, `server/security.mjs`, the updated server/frontend files and these instructions. Do not upload `.tools/`, `node_modules/`, `build/`, `dist/`, `data/` or real passwords; they are ignored.

## 2. Create a Railway service

1. Sign in at https://railway.com/ using GitHub.
2. Select **New Project → Deploy from GitHub repo**, then choose your DBX repository.
3. Choose **Add Variables** before the initial deploy, if offered. If deployment starts immediately, add the variables below and redeploy afterward.
4. Railway automatically detects the root `Dockerfile`; do not configure a separate frontend or a custom build/start command. The Dockerfile builds React, compiles C++ for Linux and starts Node.

Official guide: https://docs.railway.com/quick-start

## 3. Set these variables

Open the service's **Variables** tab:

| Variable | Value |
| --- | --- |
| `DBX_AUTH_USER` | `dbx` |
| `DBX_AUTH_PASSWORD` | Your own unique password, at least 16 characters |
| `DBX_DATA_DIR` | `/data` |

`DBX_HOST=0.0.0.0` is already set by the Docker image. Railway supplies `PORT`; do not hard-code it. Never put your real password in GitHub, Dockerfile, screenshots or frontend variables.

To generate a random password yourself in PowerShell, run:

```powershell
[guid]::NewGuid().ToString('N')
```

Copy the output directly into Railway's `DBX_AUTH_PASSWORD` variable. DBX deliberately refuses to start in hosted mode without a password of at least 16 characters.

## 4. Attach persistent storage

Add a **Volume**, attach it to the DBX service and set its **mount path to `/data`**. This stores records, query history and benchmark results across service restarts and redeployments.

Keep **one service replica**. This mini engine is a single-process database and does not support shared-volume multi-writer replicas.

The container entrypoint handles the root-owned volume, then drops to the `node` user before starting the application. No `RAILWAY_RUN_UID` override is required.

Official volume guide: https://docs.railway.com/volumes

## 5. Configure readiness and publish the domain

1. In service **Settings**, set **Healthcheck Path** to `/api/health`. A 60-second healthcheck timeout is sufficient for the small demonstration database.
2. Deploy the service. The healthcheck is intentionally public and returns only `{ "ok": true }`; all database pages and data APIs require your password.
3. Go to **Settings → Networking → Public Networking → Generate Domain**.
4. Redeploy once after generating the domain so Railway's `RAILWAY_PUBLIC_DOMAIN` is available to the server.
5. Open the generated **HTTPS** URL. Enter username `dbx` and the password you set. The browser provides the sign-in prompt.

If the page says **Host is not configured**, add `DBX_PUBLIC_URL` with the full generated HTTPS origin, for example `https://your-service.up.railway.app`, and redeploy. Use no path or trailing extra text. The same variable supports a custom HTTPS domain.

DBX accepts only the configured public domain, validates request origins and redirects public HTTP requests to HTTPS before challenging for a password. It does not trust a visitor's `X-Forwarded-Host` header.

Official domain guide: https://docs.railway.com/networking/public-networking

## 6. Test the hosted database

Your existing local `data/` is not uploaded. A fresh service starts empty; choose **Load sample Students table** after signing in.

Run this query in the editor:

```sql
SELECT * FROM Students WHERE ID = 103;
```

Check Tables and Data Structures. Restart or redeploy the service, sign in again if prompted, and confirm the records remain. If they disappear, check the volume mount and `DBX_DATA_DIR` before adding important records.

Benchmark charts start unmeasured on the hosted server. Run the benchmark suite there to obtain measurements from that server; the Windows measurements in `reports/` are only a reference artifact.

Anyone you share the password with can edit the same database. This is a password-protected project demonstration, not a system with separate user accounts or per-user databases. Browser-stored drafts and snippets remain specific to each browser. Use a private browsing window if you want sign-in credentials discarded when the window closes.

## Local container test (optional)

With Docker running:

To run the automated, isolated container check (build, real Linux C++ queries, authentication, dynamic port, non-root execution and data surviving container replacement):

```powershell
npm.cmd run test:container
```

It uses a disposable test password and labelled test volume, then removes its own containers and volume. It never uses your local database. For a manual container instead:

```powershell
docker build -t dbx .
```

Copy `.env.example` to an ignored `.env` file and fill in your own password. Leave `DBX_PUBLIC_URL` unset for a loopback-only container test. Then:

```powershell
docker volume create dbx-data
docker run --name dbx -p 127.0.0.1:3002:3001 --env-file .env -v dbx-data:/data dbx
```

Open http://127.0.0.1:3002 and sign in. This port binding is deliberately local; production uses the Railway HTTPS URL. Stop the test container with `docker stop dbx`. Keep the volume to retain its records.

## Troubleshooting

- **Hosted access requires DBX_AUTH_PASSWORD:** add a unique password of at least 16 characters in Railway Variables, then redeploy.
- **Host is not configured:** generate a domain, redeploy, or explicitly set `DBX_PUBLIC_URL` to your HTTPS origin.
- **Healthcheck fails:** verify the path `/api/health`, the runtime logs, the mounted volume and write permissions. The app uses Railway's `PORT` automatically.
- **Wrong password:** use `DBX_AUTH_USER` (default `dbx`) and `DBX_AUTH_PASSWORD`. Changing either variable requires a redeploy.
- **Build fails:** inspect Railway Build Logs. The service must build using the root Dockerfile; it needs neither the Windows executable nor the local compiler folder.
- **Data missing after redeploy:** ensure the service has a persistent volume mounted at `/data`, `DBX_DATA_DIR=/data`, and one replica. Empty containers do not import local data automatically.

Review Railway's current plan and storage allowance in its dashboard before deploying; no paid service is created by the preparation files themselves.
