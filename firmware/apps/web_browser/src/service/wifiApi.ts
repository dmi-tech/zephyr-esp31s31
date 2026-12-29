// wifiApi.ts
import { webSocketUrl } from "./apiUrl";
import { assertDashboardMutationAllowed } from "./boardStatus";

export interface WiFiNetwork {
  ssid: string;
  secure: boolean;
  rssi?: number;
  is_connected?: boolean;
  ip?: string;
}

export interface ConnectParams {
  ssid: string;
  password: string;
}

/**
 * Connect to a WiFi network
 */
export const connectToWiFi = async (params: ConnectParams): Promise<void> => {
  await assertDashboardMutationAllowed("wifi");
  const response = await fetch("/api/ap-sta", {
    method: "POST",
    headers: {
      "Content-Type": "application/json",
    },
    body: JSON.stringify(params),
  });

  if (!response.ok) {
    throw new Error("Failed to connect to WiFi");
  }
};

/**
 * WebSocket handler for WiFi scanning with continuous connection support.
 * Supports pausing auto-scan while user is interacting with the list.
 */
export class WiFiScanner {
  private ws: WebSocket | null = null;
  private cancelled = false;
  private reconnectTimeout: number | null = null;
  private isConnecting = false;
  private autoScanInterval: number | null = null;
  private paused = false;

  constructor(
    private onNetworksUpdate: (networks: WiFiNetwork[]) => void,
    private onError: (error: string) => void,
    private onLoadingChange: (loading: boolean) => void
  ) {}

  connect() {
    if (this.cancelled || this.isConnecting) return;

    this.isConnecting = true;

    try {
      this.ws = new WebSocket(webSocketUrl("/ws-api/wifi"));

      this.ws.onopen = () => {
        if (this.cancelled) {
          this.ws?.close();
          return;
        }
        this.isConnecting = false;
        this.onLoadingChange(true);
        this.onError("");
        this.ws?.send?.(JSON.stringify({ cmd: "scan" }));
        this.startAutoScan();
      };

      this.ws.onmessage = (event) => {
        if (this.cancelled) return;
        try {
          const payload = JSON.parse(event.data);
          const list =
            payload?.networks ??
            payload?.wifi ??
            (Array.isArray(payload) ? payload : []);

          if (Array.isArray(list)) {
            const normalized = list
              .map((item) => {
                if (typeof item === "string") {
                  return { ssid: item, secure: true };
                }
                if (item && typeof item === "object") {
                  return {
                    ssid: item.ssid ?? item.SSID ?? "",
                    secure:
                      item.secure ??
                      item.security ??
                      item.auth ??
                      item.locked ??
                      true,
                    rssi: item.rssi ?? item.signal ?? item.level,
                    is_connected: item.is_connected ?? false,
                    ip: item.ip ?? item.ipv4 ?? "",
                  };
                }
                return null;
              })
              .filter((item) => item && item.ssid) as WiFiNetwork[];

            this.onNetworksUpdate(normalized);
            this.onLoadingChange(false);

            if (!normalized.length) {
              this.onError("Không tìm thấy mạng WiFi nào.");
            }
          } else {
            throw new Error("Invalid WiFi payload");
          }
        } catch (err) {
          console.error("Failed to parse WiFi list:", err);
          this.onError("Không đọc được danh sách WiFi.");
          this.onLoadingChange(false);
        }
      };

      this.ws.onerror = () => {
        if (this.cancelled) return;
        this.isConnecting = false;
        this.onError("Không thể kết nối tới thiết bị WiFi.");
        this.onLoadingChange(false);
        this.scheduleReconnect();
      };

      this.ws.onclose = () => {
        if (this.cancelled) return;
        this.isConnecting = false;
        this.onLoadingChange(false);
        this.stopAutoScan();
        this.scheduleReconnect();
      };
    } catch (error) {
      console.error("Failed to open WiFi WebSocket:", error);
      this.isConnecting = false;
      this.onError("Không thể mở kết nối WiFi.");
      this.onLoadingChange(false);
      this.scheduleReconnect();
    }
  }

  private startAutoScan() {
    this.stopAutoScan();
    this.autoScanInterval = window.setInterval(() => {
      if (!this.paused) {
        this.scan();
      }
    }, 12000);
  }

  private stopAutoScan() {
    if (this.autoScanInterval) {
      clearInterval(this.autoScanInterval);
      this.autoScanInterval = null;
    }
  }

  /** Pause auto-scan (e.g. user is selecting a network) */
  pause() {
    this.paused = true;
  }

  /** Resume auto-scan */
  resume() {
    this.paused = false;
  }

  private scheduleReconnect() {
    if (this.cancelled) return;

    if (this.reconnectTimeout) {
      clearTimeout(this.reconnectTimeout);
    }

    this.reconnectTimeout = window.setTimeout(() => {
      if (!this.cancelled) {
        this.connect();
      }
    }, 5000);
  }

  disconnect() {
    this.cancelled = true;
    this.stopAutoScan();

    if (this.reconnectTimeout) {
      clearTimeout(this.reconnectTimeout);
      this.reconnectTimeout = null;
    }

    if (this.ws) {
      if (
        this.ws.readyState === WebSocket.OPEN ||
        this.ws.readyState === WebSocket.CONNECTING
      ) {
        this.ws.close();
      }
      this.ws = null;
    }
  }

  /** Trigger a single scan on the existing connection */
  scan() {
    if (this.ws && this.ws.readyState === WebSocket.OPEN && !this.cancelled) {
      this.onLoadingChange(true);
      this.ws.send(JSON.stringify({ cmd: "scan" }));
    }
  }
}
