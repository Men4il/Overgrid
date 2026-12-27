# Overgrid Plugin Submission Gateway (Cloudflare Worker)

Бесплатный serverless-шлюз (до 100 000 запросов в сутки на Cloudflare Free Tier), который позволяет **кому угодно** публиковать плагин в общий каталог Overgrid простой вставкой ссылки на GitHub-репозиторий (`https://github.com/owner/repo`) прямо внутри Overgrid или на сайте веб-каталога — **без GitHub Issues и без авторизации**.

## Деплой за 2 минуты

1. Создайте **Fine-Grained Personal Access Token** на GitHub (`Settings → Developer settings → Fine-grained tokens`):
   - Repository access: **Only select repositories → `Men4il/Overgrid`**
   - Permissions: **Repository permissions → Contents: Read and write** (достаточно для `repository_dispatch`).
2. Разверните Worker:
   ```bash
   cd cloudflare-worker
   npx wrangler login
   npx wrangler secret put GITHUB_TOKEN
   npx wrangler deploy
   ```
3. Скопируйте полученный URL (например, `https://overgrid-plugin-submit.<your-subdomain>.workers.dev`) и укажите его в `docs/registry/registry.json`:
   ```json
   "submitEndpoint": "https://overgrid-plugin-submit.<your-subdomain>.workers.dev/api/submit"
   ```
4. Запушьте `docs/registry/registry.json` — **пересобирать `GridOverlay.exe` не нужно**, все клиенты и веб-каталог автоматически подхватят `submitEndpoint`!
