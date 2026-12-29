import type { ComponentChildren } from "preact";
import { useState, useEffect, useRef } from "preact/hooks";
import { WifiIconSolid, LockIcon } from "../components/icons";
import { useIsMobile } from "../utils/useMediaQuery";
import { connectToWiFi, WiFiScanner, WiFiNetwork } from "../service/wifiApi";
import { UI_RULES } from "../ui/ui-rules";
import { Wifi } from "lucide-preact";
import { useBoardStatus } from "../utils/useBoardStatus";
import { usesProtectedWiFiSetup } from "../service/boardStatus";
import { DiagnosticNotice, ProtectedWiFiInstructions } from "../components/DiagnosticNotice";

export interface ConnectedDeviceProps {
  sidebarExpanded?: boolean;
  pageTitle?: string;
  introText?: string;
  submitLabel?: string;
  onSubmitSuccess?: () => void;
  footerAction?: ComponentChildren;
}

export const ConnectedDevice = ({
  sidebarExpanded = false,
  pageTitle = "Connected Device",
  introText,
  submitLabel = "Connect",
  onSubmitSuccess,
  footerAction,
}: ConnectedDeviceProps) => {
  const access = useBoardStatus();
  const protectedSetup = usesProtectedWiFiSetup(access.status);
  const [ssid, setSsid] = useState<string>("");
  const [password, setPassword] = useState<string>("");
  const [isLoading, setIsLoading] = useState<boolean>(false);
  const [wifiList, setWifiList] = useState<WiFiNetwork[]>([]);
  const [wifiLoading, setWifiLoading] = useState(false);
  const [wifiError, setWifiError] = useState<string | null>(null);
  const [activeWifiSsid, setActiveWifiSsid] = useState<string | null>(null); // Track just connected WiFi
  const [showSuccessPopup, setShowSuccessPopup] = useState(false);
  const [successMessage, setSuccessMessage] = useState<string | null>(null);
  const isMobile = useIsMobile();
  const scannerRef = useRef<WiFiScanner | null>(null);
  const prevListKeyRef = useRef<string>("");

  // Separate saved and available networks
  const savedNetworks = wifiList.filter((n) => n.is_connected);
  const availableNetworks = wifiList.filter((n) => !n.is_connected);

  const handleSubmit = async (e: Event) => {
    e.preventDefault();
    setIsLoading(true);
    setWifiError(null);
    try {
      await connectToWiFi({ ssid, password });

      setActiveWifiSsid(ssid);

      // Update the wifi list to mark the new network as connected
      setWifiList((prevList) =>
        prevList.map((network) => ({
          ...network,
          is_connected: network.ssid === ssid ? true : network.is_connected,
        })),
      );

      setSuccessMessage(
        `The device accepted the Wi-Fi connection request for ${ssid}.`,
      );
      setShowSuccessPopup(true);
      setTimeout(() => {
        setShowSuccessPopup(false);
        setSuccessMessage(null);
        onSubmitSuccess?.();
      }, 8000);
      setSsid("");
      setPassword("");
    } catch (error) {
      console.error("Failed to connect:", error);
      setWifiError("The device did not accept the Wi-Fi connection request.");
    } finally {
      setIsLoading(false);
    }
  };

  useEffect(() => {
    if (access.loading || access.error || protectedSetup) return;
    const scanner = new WiFiScanner(
      (networks) => {
        // Only update state when list actually changed (avoids re-render flicker while user interacts)
        const key = networks
          .map((n) => `${n.ssid}:${n.is_connected}:${n.ip ?? ""}`)
          .join("|");
        if (key !== prevListKeyRef.current) {
          prevListKeyRef.current = key;
          setWifiList(networks);
        }
        const current = networks.find((network) => network.is_connected);
        if (current) {
          setActiveWifiSsid(current.ssid);
        }
      },
      (error) => setWifiError(error || null),
      (loading) => setWifiLoading(loading),
    );

    scannerRef.current = scanner;
    scanner.connect();

    return () => {
      scanner.disconnect();
      scannerRef.current = null;
    };
  }, [access.loading, access.error, protectedSetup]);

  // Pause auto-scan when user has selected an SSID (interacting with form)
  useEffect(() => {
    if (ssid.length > 0) {
      scannerRef.current?.pause();
    } else {
      scannerRef.current?.resume();
    }
  }, [ssid]);

  if (access.loading || access.error || protectedSetup) {
    return <DiagnosticNotice title={pageTitle} sidebarExpanded={sidebarExpanded}
      message={access.loading ? "Checking device capabilities..." : access.error || "Read-only dashboard: Wi-Fi changes use protected setup."}>
      {!access.loading && !access.error && <ProtectedWiFiInstructions />}
      {footerAction}
    </DiagnosticNotice>;
  }

  const getSignalLevel = (rssi?: number) => {
    if (typeof rssi !== "number") return 0;
    if (rssi > -55) return 4;
    if (rssi > -65) return 3;
    if (rssi > -75) return 2;
    if (rssi > -85) return 1;
    return 0;
  };

  const renderSignalBars = (rssi?: number) => {
    const level = getSignalLevel(rssi);
    return (
      <div class="flex items-end gap-0.5">
        {[1, 2, 3, 4].map((bar) => (
          <span
            key={bar}
            class={`block w-1 rounded-sm transition-colors duration-200 ${
              bar <= level ? "bg-gray-600" : "bg-gray-300"
            }`}
            style={{ height: `${bar * 5}px` }}
          />
        ))}
      </div>
    );
  };

  const renderNetworkItem = (
    network: WiFiNetwork,
    idx: number,
    isSaved: boolean,
  ) => {
    const isActive = activeWifiSsid === network.ssid;

    return (
      <button
        type="button"
        key={`${network.ssid}-${idx}`}
        class={`w-full flex items-center justify-between px-4 py-4 text-left transition-all ${
          isActive
            ? "bg-green-100 border-l-4 border-l-green-600"
            : isSaved
              ? "bg-blue-50 border-l-4 border-l-blue-400 hover:bg-blue-100"
              : "hover:bg-gray-50"
        }`}
        onClick={() => {
          setSsid(network.ssid);
        }}
      >
        <div class="flex flex-col flex-1">
          <div class="flex items-center gap-2 mb-1">
            <span
              class={`font-semibold ${
                isActive
                  ? "text-green-800"
                  : isSaved
                    ? "text-blue-800"
                    : "text-gray-800"
              }`}
            >
              {network.ssid}
            </span>
            {isActive && (
              <span class="inline-flex items-center px-2 py-0.5 rounded-full text-xs font-medium bg-green-600 text-white">
                <svg
                  class="w-3 h-3 mr-1"
                  fill="currentColor"
                  viewBox="0 0 20 20"
                >
                  <path
                    fillRule="evenodd"
                    d="M10 18a8 8 0 100-16 8 8 0 000 16zm3.707-9.293a1 1 0 00-1.414-1.414L9 10.586 7.707 9.293a1 1 0 00-1.414 1.414l2 2a1 1 0 001.414 0l4-4z"
                    clipRule="evenodd"
                  />
                </svg>
                Active
              </span>
            )}
            {isSaved && !isActive && (
              <span class="inline-flex items-center px-2 py-0.5 rounded-full text-xs font-medium bg-blue-100 text-blue-800">
                Saved
              </span>
            )}
          </div>
          <span
            class={`text-xs ${
              isActive
                ? "text-green-700"
                : isSaved
                  ? "text-blue-700"
                  : "text-gray-500"
            }`}
          >
            {network.secure ? "Protected" : "Open"}
          </span>
          {isActive && network.ip && network.ip !== "0.0.0.0" && (
            <span class="mt-1 text-xs font-mono text-green-800">
              IP: {network.ip}
            </span>
          )}
        </div>

        <div class="flex items-center gap-3 text-gray-500">
          {network.secure && <LockIcon />}
          {renderSignalBars(network.rssi)}
        </div>
      </button>
    );
  };

  return (
    <div class="flex flex-col w-full h-full">
      {/* Success Popup */}
      {showSuccessPopup && successMessage && (
        <div class="fixed top-6 right-6 z-50 bg-green-600 text-white px-5 py-3 rounded-xl flex items-center gap-3 transition-all duration-300">
          <svg
            class="w-5 h-5"
            fill="none"
            stroke="currentColor"
            viewBox="0 0 24 24"
          >
            <path
              strokeLinecap="round"
              strokeLinejoin="round"
              strokeWidth={2}
              d="M9 12l2 2 4-4m6 2a9 9 0 11-18 0 9 9 0 0118 0z"
            />
          </svg>
          <span class="font-semibold">{successMessage}</span>
        </div>
      )}

      {/* PAGE HEADER */}
      <div
        class={`bg-white border-b border-gray-300 w-full h-20 flex items-center ${sidebarExpanded ? UI_RULES.header.paddingExpanded : UI_RULES.header.paddingCollapsed}`}
      >
        <h1 class="w-full px-4 text-center text-xl font-semibold text-gray-900 md:px-6 md:!text-left">
          {pageTitle}
        </h1>
      </div>

      {/* PAGE CONTENT */}
      <div
        class={`flex w-full flex-1 bg-[#f0f0f0] ${isMobile ? "items-start p-4" : "items-center justify-center p-8"}`}
      >
        <div class={`w-full ${isMobile ? "max-w-full" : "max-w-2xl"}`}>
          <section class={UI_RULES.layout.section}>
            <div class="flex items-center justify-center mb-6">
              <div class="bg-primary p-3 text-white rounded-full">
                <Wifi />
              </div>
            </div>

            <h2 class={`${UI_RULES.layout.sectionHeader} text-center mb-6`}>
              WiFi Connection
            </h2>

            {introText && (
              <div class="mb-6 rounded-lg bg-gray-50 px-4 py-5 text-center text-sm font-medium text-gray-700">
                {introText}
              </div>
            )}

            {/* Scanning Status */}
            <div class="flex items-center justify-between mb-4 text-sm text-gray-600">
              <span class="font-medium">{wifiList.length} networks found</span>
              {wifiLoading && (
                <span class="flex items-center gap-2 animate-pulse text-primary">
                  <svg class="animate-spin h-4 w-4" viewBox="0 0 24 24">
                    <circle
                      class="opacity-25"
                      cx="12"
                      cy="12"
                      r="10"
                      stroke="currentColor"
                      strokeWidth="4"
                      fill="none"
                    />
                    <path
                      class="opacity-75"
                      fill="currentColor"
                      d="M4 12a8 8 0 018-8V0C5.373 0 0 5.373 0 12h4zm2 5.291A7.962 7.962 0 014 12H0c0 3.042 1.135 5.824 3 7.938l3-2.647z"
                    />
                  </svg>
                  Scanning...
                </span>
              )}
            </div>

            {wifiError && (
              <div class="text-sm text-red-600 mb-4 p-3 bg-red-50 rounded-lg border border-red-200">
                {wifiError}
              </div>
            )}

            {/* Saved Networks Section */}
            {savedNetworks.length > 0 && (
              <div class="mb-4">
                <div class="flex items-center gap-2 mb-2">
                  <svg
                    class="w-4 h-4 text-blue-600"
                    fill="none"
                    stroke="currentColor"
                    viewBox="0 0 24 24"
                  >
                    <path
                      strokeLinecap="round"
                      strokeLinejoin="round"
                      strokeWidth={2}
                      d="M5 13l4 4L19 7"
                    />
                  </svg>
                  <h3 class="text-sm font-semibold text-gray-700">
                    Saved Networks ({savedNetworks.length})
                  </h3>
                </div>
                <div class="border border-blue-200 rounded-lg divide-y divide-blue-100">
                  {savedNetworks.map((network, idx) =>
                    renderNetworkItem(network, idx, true),
                  )}
                </div>
              </div>
            )}

            {/* Available Networks Section */}
            {availableNetworks.length > 0 && (
              <div class="mb-4">
                <div class="flex items-center gap-2 mb-2">
                  <svg
                    class="w-4 h-4 text-gray-600"
                    fill="none"
                    stroke="currentColor"
                    viewBox="0 0 24 24"
                  >
                    <path
                      strokeLinecap="round"
                      strokeLinejoin="round"
                      strokeWidth={2}
                      d="M8.111 16.404a5.5 5.5 0 017.778 0M12 20h.01m-7.08-7.071c3.904-3.905 10.236-3.905 14.141 0M1.394 9.393c5.857-5.857 15.355-5.857 21.213 0"
                    />
                  </svg>
                  <h3 class="text-sm font-semibold text-gray-700">
                    Available Networks ({availableNetworks.length})
                  </h3>
                </div>
                <div class="max-h-60 overflow-y-auto border border-gray-200 rounded-lg divide-y divide-gray-200">
                  {availableNetworks.map((network, idx) =>
                    renderNetworkItem(network, idx, false),
                  )}
                </div>
              </div>
            )}

            {!wifiList.length && !wifiLoading && !wifiError && (
              <div class="px-4 py-8 text-center text-gray-500 mb-4">
                <svg
                  class="w-12 h-12 mx-auto mb-2 text-gray-300"
                  fill="none"
                  stroke="currentColor"
                  viewBox="0 0 24 24"
                >
                  <path
                    strokeLinecap="round"
                    strokeLinejoin="round"
                    strokeWidth={2}
                    d="M20 13V6a2 2 0 00-2-2H6a2 2 0 00-2 2v7m16 0v5a2 2 0 01-2 2H6a2 2 0 01-2-2v-5m16 0h-2.586a1 1 0 00-.707.293l-2.414 2.414a1 1 0 01-.707.293h-3.172a1 1 0 01-.707-.293l-2.414-2.414A1 1 0 006.586 13H4"
                  />
                </svg>
                No WiFi networks found
              </div>
            )}

            {/* Connection Form */}
            <form onSubmit={handleSubmit} class="space-y-4">
              <div class={UI_RULES.form.fieldContainer}>
                <label class={UI_RULES.text.label}>Network Name (SSID)</label>
                <div class="relative">
                  <div class="absolute inset-y-0 left-0 pl-3 flex items-center pointer-events-none text-gray-400">
                    <WifiIconSolid />
                  </div>
                  <input
                    type="text"
                    value={ssid}
                    onChange={(e) =>
                      setSsid((e.target as HTMLInputElement).value)
                    }
                    required
                    class="w-full pl-10 pr-3 py-2.5 border border-gray-300 text-gray-700 rounded-lg focus:outline-none focus:border-primary focus:ring-1 focus:ring-primary transition-colors"
                    placeholder="Enter network name"
                  />
                </div>
              </div>

              <div class={UI_RULES.form.fieldContainer}>
                <label class={UI_RULES.text.label}>Password</label>
                <div class="relative">
                  <div class="absolute inset-y-0 left-0 pl-3 flex items-center pointer-events-none text-gray-400">
                    <LockIcon />
                  </div>
                  <input
                    type="password"
                    value={password}
                    onChange={(e) =>
                      setPassword((e.target as HTMLInputElement).value)
                    }
                    required
                    class="w-full pl-10 pr-3 py-2.5 border border-gray-300 text-gray-700 rounded-lg focus:outline-none focus:border-primary focus:ring-1 focus:ring-primary transition-colors"
                    placeholder="Enter password"
                  />
                </div>
              </div>

              <div class="flex justify-center mt-6">
                <button
                  type="submit"
                  disabled={isLoading}
                  class={`w-auto px-6 py-3 ${UI_RULES.button.primary} ${
                    isLoading && "opacity-70 cursor-not-allowed"
                  }`}
                >
                  {isLoading ? (
                    <span class="flex items-center justify-center gap-2">
                      <svg
                        class="animate-spin h-5 w-5"
                        xmlns="http://www.w3.org/2000/svg"
                        fill="none"
                        viewBox="0 0 24 24"
                      >
                        <circle
                          class="opacity-25"
                          cx="12"
                          cy="12"
                          r="10"
                          stroke="currentColor"
                          strokeWidth="4"
                        />
                        <path
                          class="opacity-75"
                          fill="currentColor"
                          d="M4 12a8 8 0 018-8V0C5.373 0 0 5.373 0 12h4zm2 5.291A7.962 7.962 0 014 12H0c0 3.042 1.135 5.824 3 7.938l3-2.647z"
                        />
                      </svg>
                      Connecting...
                    </span>
                  ) : (
                    submitLabel
                  )}
                </button>
              </div>
              {footerAction && (
                <div class="mt-3 flex justify-center">{footerAction}</div>
              )}
            </form>
          </section>
        </div>
      </div>
    </div>
  );
};
