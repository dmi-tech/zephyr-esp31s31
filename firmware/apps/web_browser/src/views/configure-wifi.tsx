import { ConnectedDevice } from "./connected-device";
import type { ComponentChildren } from "preact";
import { useLocation } from "wouter";

interface ConfigureWifiProps {
  sidebarExpanded?: boolean;
}

export const ConfigureWifi = ({
  sidebarExpanded = false,
}: ConfigureWifiProps) => {
  const [, setLocation] = useLocation();
  const goToLogin = () => setLocation("/login");
  const footerAction: ComponentChildren = (
    <button
      type="button"
      onClick={goToLogin}
      class="rounded-lg bg-gray-100 px-4 py-2 text-sm font-medium text-gray-700 transition-colors hover:bg-gray-200 active:bg-gray-300"
    >
      Back to Login
    </button>
  );

  return (
    <div class="min-h-screen bg-[#f0f0f0]">
      <ConnectedDevice
        sidebarExpanded={sidebarExpanded}
        pageTitle="Configure Wifi"
        introText="Configure Wifi"
        submitLabel="Save"
        onSubmitSuccess={goToLogin}
        footerAction={footerAction}
      />
    </div>
  );
};

export default ConfigureWifi;
