import { useEffect, useState } from "react";

export function useData(path, epoch) {
  const [error, fail] = useState("");
  const [data, set] = useState();
  const [revision, bump] = useState(0);
  const reload = () => bump((n) => n + 1);
  useEffect(() => {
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
  }, [path, epoch, revision]);
  return [data, reload, error];
}
export async function mutate(path, options, reload) {
  try {
    await api(path, options);
    reload();
    toast("操作成功");
    return true;
  } catch (err) {
    toast(err.message);
    return false;
  }
}
export const date = (ts) => (ts ? new Date(ts * 1000).toLocaleString() : "尚未上报");
