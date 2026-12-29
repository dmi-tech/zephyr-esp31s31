import type { ComponentChildren } from "preact";
import { UI_RULES } from "../ui/ui-rules";

export const DiagnosticNotice = ({ title, message, sidebarExpanded = false, children }: {
  title: string; message: string; sidebarExpanded?: boolean; children?: ComponentChildren;
}) => (
  <div class="flex h-full w-full flex-col">
    <div class={`${UI_RULES.header.base} h-20 flex items-center ${sidebarExpanded ? UI_RULES.header.paddingExpanded : UI_RULES.header.paddingCollapsed}`}>
      <h1 class="w-full px-4 text-center text-xl font-semibold text-gray-900 md:px-6 md:!text-left">{title}</h1>
    </div>
    <div class="p-4 md:p-6">
      <section class={`${UI_RULES.layout.section} space-y-4 p-5`}>
        <p role="status" class="text-sm text-gray-700">{message}</p>
        {children}
      </section>
    </div>
  </div>
);

export const ProtectedWiFiInstructions = () => (
  <div class="space-y-3 text-sm text-gray-700">
    <p>This dashboard does not collect or submit Wi-Fi passwords.</p>
    <ol class="list-decimal space-y-2 pl-5">
      <li>After the board has started, hold BOOT for 3 seconds to open protected setup. Do not hold BOOT during reset.</li>
      <li>On Android or iPhone, join the setup Wi-Fi listed on this board's setup card.</li>
      <li>Open the exact HTTPS address on that setup card and use its setup code. Do not use this dashboard address for setup.</li>
    </ol>
    <p>Remote Wi-Fi configuration, when available, is under the device's Wi-Fi page in OTAFleet Console.</p>
  </div>
);
