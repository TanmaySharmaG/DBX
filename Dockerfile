# syntax=docker/dockerfile:1
FROM node:24-bookworm-slim AS web-build
WORKDIR /app
COPY package.json package-lock.json ./
RUN npm ci --no-audit --no-fund
COPY index.html tsconfig.json vite.config.ts ./
COPY public ./public
COPY src ./src
RUN npm run build:web

FROM node:24-bookworm-slim AS engine-build
RUN apt-get update && apt-get install -y --no-install-recommends gcc libc6-dev && rm -rf /var/lib/apt/lists/*
WORKDIR /app
COPY engine ./engine
COPY c-only ./c-only
RUN mkdir build && gcc -std=c17 -DDBX_WEB -O2 -Wall -Wextra c-only/core.c c-only/storage.c c-only/indexes.c c-only/sql.c c-only/inspect.c c-only/demo.c engine/json.c engine/bridge.c -lm -o build/dbx

FROM node:24-bookworm-slim AS runtime
RUN apt-get update && apt-get install -y --no-install-recommends gosu && rm -rf /var/lib/apt/lists/*
WORKDIR /app
ENV NODE_ENV=production DBX_HOST=0.0.0.0 DBX_DATA_DIR=/data
COPY --from=web-build /app/dist ./dist
COPY --from=engine-build /app/build/dbx ./build/dbx
COPY server ./server
COPY scripts/docker-entrypoint.sh /usr/local/bin/dbx-entrypoint
RUN sed -i 's/\r$//' /usr/local/bin/dbx-entrypoint && chmod 755 /usr/local/bin/dbx-entrypoint && mkdir /data
EXPOSE 3001
HEALTHCHECK --interval=30s --timeout=5s --start-period=15s CMD node -e "fetch('http://127.0.0.1:'+(process.env.PORT||3001)+'/api/health').then(r=>{if(!r.ok)process.exit(1)}).catch(()=>process.exit(1))"
ENTRYPOINT ["/usr/local/bin/dbx-entrypoint"]
CMD ["node", "server/index.mjs"]
