import { useEffect, useState } from "preact/hooks";
import { getBoardStatus, isReadOnlyDashboard, type BoardStatus } from "../service/boardStatus";

export const useBoardStatus = () => {
  const [status, setStatus] = useState<BoardStatus | null>(null);
  const [loading, setLoading] = useState(true);
  const [error, setError] = useState<string | null>(null);
  useEffect(() => {
    let active = true;
    getBoardStatus().then((value) => {
      if (active) { setStatus(value); setError(null); }
    }).catch(() => {
      if (active) { setStatus(null); setError("Device capabilities unavailable. Changes are disabled."); }
    }).finally(() => { if (active) setLoading(false); });
    return () => { active = false; };
  }, []);
  return { status, loading, error, readOnly: isReadOnlyDashboard(status) };
};
