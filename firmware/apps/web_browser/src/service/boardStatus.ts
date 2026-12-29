export interface BoardStatus {
  status?: string;
  firmware_version?: string;
  version?: string;
  model?: string;
  uptime_ms?: number;
  sta?: { connected?: boolean; ip?: string };
  capabilities?: {
    read_only?: boolean;
    wifi_configuration?: string;
    firmware_update?: string;
  };
}

export const isReadOnlyDashboard = (status: BoardStatus | null): boolean =>
  !status || status.capabilities?.read_only !== false;

export const usesProtectedWiFiSetup = (status: BoardStatus | null): boolean =>
  isReadOnlyDashboard(status) || status?.capabilities?.wifi_configuration === "protected-setup";

export const getBoardStatus = async (): Promise<BoardStatus> => {
  const response = await fetch("/api/status", {
    cache: "no-store", signal: AbortSignal.timeout(5000),
  });
  if (!response.ok) throw new Error("Device capabilities are unavailable; changes are disabled.");
  const status = await response.json();
  if (!status || typeof status !== "object" || Array.isArray(status) || status.status !== "ok" ||
      !status.capabilities || typeof status.capabilities !== "object" ||
      Array.isArray(status.capabilities) ||
      typeof status.capabilities.read_only !== "boolean") {
    throw new Error("Invalid device capabilities; changes are disabled.");
  }
  return status;
};

// Fetch fresh authority immediately before mutation; an old rendered form must
// not submit a password after switching to a read-only firmware profile.
export const assertDashboardMutationAllowed = async (action: "wifi" | "configuration") => {
  const status = await getBoardStatus();
  if (isReadOnlyDashboard(status) || (action === "wifi" && usesProtectedWiFiSetup(status))) {
    throw new Error("Read-only dashboard. Use protected Wi-Fi setup or OTAFleet Console.");
  }
};
