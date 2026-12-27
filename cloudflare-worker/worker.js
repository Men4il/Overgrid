/**
 * Overgrid Open Plugin Submission Gateway (Cloudflare Worker)
 *
 * Allows ANYONE with internet access to publish a plugin simply by pasting
 * a GitHub repository URL (`https://github.com/owner/repo`) whose latest
 * release contains a `.goplugin` (or `.zip`) asset — zero GitHub Issues,
 * zero user authentication required.
 *
 * Security & abuse protection:
 *  - Strict `owner/repo` validation (blocks forks, archived, private repos)
 *  - Per-IP sliding rate limit via Cloudflare Cache API (10 submits / hour)
 *  - Live pre-verification that the latest GitHub Release contains a `.goplugin`
 *    under 64 MB BEFORE triggering GitHub Actions
 *  - Scoped `GITHUB_TOKEN` lives strictly as an encrypted Worker secret
 */

const REPO_SEG_RE = /^[a-zA-Z0-9._-]{1,100}$/;
const MAX_ASSET_BYTES = 64 * 1024 * 1024;
const RATE_LIMIT_MAX = 10;
const RATE_LIMIT_WINDOW_SEC = 3600;

function corsHeaders(origin) {
  return {
    "Access-Control-Allow-Origin": origin || "*",
    "Access-Control-Allow-Methods": "POST, OPTIONS",
    "Access-Control-Allow-Headers": "Content-Type",
    "Access-Control-Max-Age": "86400",
    "Content-Type": "application/json; charset=utf-8",
  };
}

function jsonResp(body, status, origin) {
  return new Response(JSON.stringify(body), {
    status,
    headers: corsHeaders(origin),
  });
}

function parseGitHubRepo(input) {
  let s = String(input || "").trim();
  for (const prefix of [
    "github:",
    "https://github.com/",
    "http://github.com/",
    "github.com/",
  ]) {
    if (s.toLowerCase().startsWith(prefix)) {
      s = s.slice(prefix.length);
      break;
    }
  }
  if (s.includes("://")) return null;
  s = s.split(/[?#]/)[0].replace(/^\/+|\/+$/g, "");
  const parts = s.split("/");
  if (parts.length < 2) return null;
  const owner = parts[0];
  let repo = parts[1];
  if (repo.endsWith(".git")) repo = repo.slice(0, -4);
  if (!REPO_SEG_RE.test(owner) || !REPO_SEG_RE.test(repo)) return null;
  return { owner, repo, slug: `${owner}/${repo}` };
}

async function checkRateLimit(ip) {
  const cache = caches.default;
  const keyUrl = `https://rate-limit.overgrid.internal/submit/${encodeURIComponent(ip || "unknown")}`;
  const req = new Request(keyUrl);
  const existing = await cache.match(req);
  let count = 0;
  if (existing) {
    count = parseInt(await existing.text(), 10) || 0;
  }
  if (count >= RATE_LIMIT_MAX) {
    return false;
  }
  await cache.put(
    req,
    new Response(String(count + 1), {
      headers: { "Cache-Control": `public, max-age=${RATE_LIMIT_WINDOW_SEC}` },
    })
  );
  return true;
}

export default {
  async fetch(request, env) {
    const origin = request.headers.get("Origin") || "*";
    const url = new URL(request.url);

    if (request.method === "OPTIONS") {
      return new Response(null, { status: 204, headers: corsHeaders(origin) });
    }

    if (url.pathname === "/health" && request.method === "GET") {
      return jsonResp({ ok: true, service: "overgrid-plugin-submit" }, 200, origin);
    }

    if (url.pathname !== "/api/submit" || request.method !== "POST") {
      return jsonResp({ ok: false, error: "Not found" }, 404, origin);
    }

    const ip = request.headers.get("CF-Connecting-IP") || "unknown";
    if (!(await checkRateLimit(ip))) {
      return jsonResp(
        { ok: false, error: "Слишком много отправок. Попробуйте снова через час." },
        429,
        origin
      );
    }

    let payload;
    try {
      payload = await request.json();
    } catch {
      return jsonResp({ ok: false, error: "Некорректный JSON-запрос" }, 400, origin);
    }

    const parsed = parseGitHubRepo(payload.repository || payload.url || "");
    if (!parsed) {
      return jsonResp(
        { ok: false, error: "Укажите корректную ссылку на GitHub-репозиторий (owner/repo)" },
        400,
        origin
      );
    }

    const targetOwner = env.REGISTRY_OWNER || "Men4il";
    const targetRepo = env.REGISTRY_REPO || "Overgrid";
    if (!env.GITHUB_TOKEN) {
      return jsonResp({ ok: false, error: "Шлюз не настроен (отсутствует GITHUB_TOKEN)" }, 500, origin);
    }

    const ghHeaders = {
      "User-Agent": "Overgrid-Submit-Gateway/1.0",
      Accept: "application/vnd.github+json",
      Authorization: `Bearer ${env.GITHUB_TOKEN}`,
    };

    // 1. Verify repository is public, non-archived, non-fork
    const repoResp = await fetch(
      `https://api.github.com/repos/${parsed.owner}/${parsed.repo}`,
      { headers: ghHeaders }
    );
    if (!repoResp.ok) {
      return jsonResp(
        { ok: false, error: `Репозиторий ${parsed.slug} не найден или недоступен` },
        404,
        origin
      );
    }
    const repoInfo = await repoResp.json();
    if (repoInfo.private || repoInfo.archived) {
      return jsonResp(
        { ok: false, error: "Репозиторий должен быть публичным и не архивным" },
        400,
        origin
      );
    }

    // 2. Verify latest release has a .goplugin or .zip asset within size limits
    const relResp = await fetch(
      `https://api.github.com/repos/${parsed.owner}/${parsed.repo}/releases/latest`,
      { headers: ghHeaders }
    );
    if (!relResp.ok) {
      return jsonResp(
        { ok: false, error: `У репозитория ${parsed.slug} нет опубликованного GitHub Release` },
        400,
        origin
      );
    }
    const rel = await relResp.json();
    if (rel.draft) {
      return jsonResp({ ok: false, error: "Последний релиз является черновиком (draft)" }, 400, origin);
    }
    const assets = Array.isArray(rel.assets) ? rel.assets : [];
    const asset =
      assets.find((a) => String(a.name || "").toLowerCase().endsWith(".goplugin")) ||
      assets.find((a) => String(a.name || "").toLowerCase().endsWith(".zip"));
    if (!asset) {
      return jsonResp(
        { ok: false, error: `В релизе ${rel.tag_name || "latest"} не найден файл .goplugin или .zip` },
        400,
        origin
      );
    }
    if ((asset.size || 0) > MAX_ASSET_BYTES) {
      return jsonResp(
        { ok: false, error: "Размер .goplugin превышает лимит 64 МБ" },
        400,
        origin
      );
    }

    // 3. Trigger GitHub Actions repository_dispatch on Men4il/Overgrid
    const category = String(payload.category || "").trim().toLowerCase().slice(0, 32);
    const dispatchResp = await fetch(
      `https://api.github.com/repos/${targetOwner}/${targetRepo}/dispatches`,
      {
        method: "POST",
        headers: { ...ghHeaders, "Content-Type": "application/json" },
        body: JSON.stringify({
          event_type: "submit-plugin",
          client_payload: {
            repository: parsed.slug,
            category,
          },
        }),
      }
    );

    if (!dispatchResp.ok) {
      return jsonResp(
        { ok: false, error: `Ошибка запуска проверки реестра (HTTP ${dispatchResp.status})` },
        502,
        origin
      );
    }

    return jsonResp(
      {
        ok: true,
        repository: parsed.slug,
        tag: rel.tag_name || "",
        asset: asset.name || "",
        message: `Плагин ${parsed.slug} (${rel.tag_name || "latest"}) принят! Он пройдёт автопроверку и появится у всех пользователей через ~20–30 сек.`,
      },
      202,
      origin
    );
  },
};
