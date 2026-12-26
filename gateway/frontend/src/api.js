export function toast(message, kind = "info") {
  window.dispatchEvent(new CustomEvent("hub-toast", { detail: { message: String(message || ""), kind } }));
}

export async function api(path, opts = {}) {
  const { timeoutMs = 25000, signal: externalSignal, ...rest } = opts;
  const controller = new AbortController();
  let timedOut = false;
  const onAbort = () => controller.abort();
  if (externalSignal) {
    if (externalSignal.aborted) controller.abort();
    else externalSignal.addEventListener("abort", onAbort, { once: true });
  }
  const timer = timeoutMs > 0 ? setTimeout(() => {
    timedOut = true;
    controller.abort();
  }, timeoutMs) : null;

  try {
    const res = await fetch(path, {
      credentials: "same-origin",
      ...rest,
      signal: controller.signal,
    });
    if (res.status === 401) {
      window.dispatchEvent(new Event("hub-auth"));
    }
    if (!res.ok) {
      let msg = await res.text();
      try {
        const parsed = JSON.parse(msg);
        msg = parsed.detail || parsed.error || msg;
      } catch {}
      const err = new Error(msg || `HTTP ${res.status}`);
      err.status = res.status;
      throw err;
    }
    const ct = res.headers.get("content-type") || "";
    return ct.includes("application/json") ? await res.json() : res;
  } catch (err) {
    if (timedOut) throw new Error("请求超时，请检查网关连接");
    throw err;
  } finally {
    if (timer) clearTimeout(timer);
    if (externalSignal) externalSignal.removeEventListener("abort", onAbort);
  }
}

export function apiJson(path, method, body, opts = {}) {
  return api(path, {
    ...opts,
    method,
    headers: { "Content-Type": "application/json", ...(opts.headers || {}) },
    body: JSON.stringify(body),
  });
}
