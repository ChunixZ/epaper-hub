import { useCallback, useEffect, useState } from "react";
import { api, toast } from "./api";

export function useData(path, epoch = 0, enabled = true) {
  const [error, fail] = useState("");
  const [data, set] = useState();
  const [revision, bump] = useState(0);
  const reload = useCallback(() => bump((n) => n + 1), []);
  useEffect(() => {
    if (!enabled || !path) return;
    const ac = new AbortController();
    api(path, { signal: ac.signal })
      .then((result) => {
        if (!ac.signal.aborted) {
          set(result);
          fail("");
        }
      })
      .catch((err) => {
        if (!ac.signal.aborted) fail(err.message);
      });
    return () => ac.abort();
  }, [path, epoch, revision, enabled]);
  return [data, reload, error];
}

export async function mutate(path, options, reload, successMsg = "操作成功") {
  try {
    await api(path, options);
    reload?.();
    if (successMsg) toast(successMsg);
    return true;
  } catch (err) {
    toast(err.message);
    return false;
  }
}

export const date = (ts) => (ts ? new Date(ts * 1000).toLocaleString() : "尚未上报");
