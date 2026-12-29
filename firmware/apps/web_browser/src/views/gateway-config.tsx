import type { ComponentChildren } from "preact";
import { useEffect, useState } from "preact/hooks";
import { DiagnosticNotice } from "../components/DiagnosticNotice";
import {
  getGatewayConfig,
  type GatewayConfigData,
  type GatewayStatusPill,
} from "../service/gatewayConfigApi";
import { UI_RULES, cn } from "../ui/ui-rules";
import { useIsMobile } from "../utils/useMediaQuery";
import { useBoardStatus } from "../utils/useBoardStatus";

interface GatewayConfigProps {
  sidebarExpanded?: boolean;
}

const StatusPill = ({ label, active }: GatewayStatusPill) => (
  <div
    class={cn(
      "inline-flex items-center gap-2 rounded-full border px-4 py-2 text-sm font-medium",
      active
        ? "border-primary/30 bg-primary/10 text-gray-900"
        : "border-gray-300 bg-white text-gray-500",
    )}
  >
    <span
      class={cn(
        "h-2.5 w-2.5 rounded-full",
        active ? "bg-primary" : "bg-gray-300",
      )}
    />
    {label}
  </div>
);

const GatewaySection = ({
  title,
  icon,
  children,
}: {
  title: string;
  icon: string;
  children?: ComponentChildren;
}) => (
  <section class={cn(UI_RULES.layout.section, "rounded-2xl p-5 md:p-6")}>
    <div class="mb-5 flex items-center gap-2 text-gray-900">
      <span class="text-sm text-primary">{icon}</span>
      <h2 class="text-lg font-semibold">{title}</h2>
    </div>
    {children}
  </section>
);

const GatewayConfig = ({ sidebarExpanded = false }: GatewayConfigProps) => {
  const access = useBoardStatus();
  const isMobile = useIsMobile();
  const [gatewayConfig, setGatewayConfig] = useState<GatewayConfigData | null>(
    null,
  );
  const [gatewayConfigError, setGatewayConfigError] = useState<string | null>(
    null,
  );

  useEffect(() => {
    let cancelled = false;

    const loadGatewayConfig = async () => {
      try {
        const data = await getGatewayConfig();
        if (cancelled) return;
        setGatewayConfig(data);
        setGatewayConfigError(null);
      } catch (error) {
        console.error("Failed to load gateway config:", error);
        if (cancelled) return;
        setGatewayConfig(null);
        setGatewayConfigError(
          "Gateway routing data is unavailable from this firmware.",
        );
      }
    };

    loadGatewayConfig();
    return () => {
      cancelled = true;
    };
  }, []);

  if (access.loading || access.error || access.readOnly || !gatewayConfig) {
    const message = access.loading
      ? "Checking device capabilities..."
      : access.error ||
        (access.readOnly
          ? "Read-only dashboard: gateway routing is not supported by this firmware."
          : gatewayConfigError || "Loading gateway routing data...");

    return (
      <DiagnosticNotice
        title="Gateway routing"
        sidebarExpanded={sidebarExpanded}
        message={message}
      />
    );
  }

  return (
    <div class="flex h-full w-full flex-col">
      <div
        class={`${UI_RULES.header.base} h-20 flex items-center ${sidebarExpanded ? UI_RULES.header.paddingExpanded : UI_RULES.header.paddingCollapsed}`}
      >
        <div
          class={cn(
            "flex w-full items-center gap-4 px-4 md:px-6",
            isMobile ? "flex-col items-start py-3" : "justify-between",
          )}
        >
          <h1 class="text-xl font-semibold text-gray-900">Gateway routing</h1>
          <div class={cn("flex flex-wrap gap-3", isMobile ? "w-full" : "")}>
            {gatewayConfig.status_pills.map((pill) => (
              <div key={pill.label}>
                <StatusPill label={pill.label} active={pill.active} />
              </div>
            ))}
          </div>
        </div>
      </div>

      <div
        class={cn(
          "flex w-full flex-1 self-stretch flex-col overflow-y-auto px-4 py-4 md:px-6 md:py-6",
          UI_RULES.colors.bgGrayLight,
        )}
      >
        <div class="mb-6 rounded-md border border-sky-200 bg-sky-50 px-3 py-2 text-sm text-sky-800">
          Live routing data is shown below. Configuration changes require a
          board-provided update API and are deliberately unavailable here until
          that API is implemented.
        </div>

        <div class="space-y-5">
          <GatewaySection title="Interface mapping" icon="[]">
            <div class="overflow-x-auto">
              <table class="min-w-full border border-gray-200 text-sm">
                <thead class="bg-gray-50">
                  <tr>
                    <th class="border border-gray-200 px-4 py-3 text-left font-semibold text-gray-700">
                      From \ To
                    </th>
                    {gatewayConfig.matrix_columns.map((column) => (
                      <th
                        key={column}
                        class="border border-gray-200 px-4 py-3 text-center font-semibold text-gray-700"
                      >
                        {column}
                      </th>
                    ))}
                  </tr>
                </thead>
                <tbody>
                  {gatewayConfig.matrix_rows.map((row) => (
                    <tr key={row.source}>
                      <td class="border border-gray-200 bg-gray-50 px-4 py-3 font-semibold text-gray-900">
                        {row.source}
                      </td>
                      {row.cells.map((cell, index) => (
                        <td
                          key={`${row.source}-${gatewayConfig.matrix_columns[index]}`}
                          class="border border-gray-200 px-4 py-3 text-center"
                        >
                          {cell.active ? (
                            <span class="inline-block h-2.5 w-2.5 rounded-full bg-primary" />
                          ) : cell.idle ? (
                            <span class="text-gray-400">--</span>
                          ) : (
                            <span class="text-gray-300">.</span>
                          )}
                        </td>
                      ))}
                    </tr>
                  ))}
                </tbody>
              </table>
            </div>
          </GatewaySection>

          <GatewaySection title="Routing rules" icon="::">
            <div class="overflow-x-auto">
              <table class="min-w-[960px] w-full text-sm">
                <thead>
                  <tr class="border-b border-gray-200 text-left text-xs uppercase tracking-wide text-gray-500">
                    <th class="px-3 py-3 font-semibold">#</th>
                    <th class="px-3 py-3 font-semibold">Source</th>
                    <th class="px-3 py-3 font-semibold">Filter / Register</th>
                    <th class="px-3 py-3 font-semibold">Direction</th>
                    <th class="px-3 py-3 font-semibold">Destination</th>
                    <th class="px-3 py-3 font-semibold">MQTT topic</th>
                    <th class="px-3 py-3 font-semibold">State</th>
                  </tr>
                </thead>
                <tbody>
                  {gatewayConfig.routing_rules.map((rule) => (
                    <tr key={rule.id} class="border-b border-gray-100 last:border-b-0">
                      <td class="px-3 py-4 font-medium text-gray-900">{rule.id}</td>
                      <td class="px-3 py-4">{rule.source}</td>
                      <td class="px-3 py-4">{rule.filter}</td>
                      <td class="px-3 py-4 text-base font-semibold text-primary">{rule.dir}</td>
                      <td class="px-3 py-4">{rule.destination}</td>
                      <td class="px-3 py-4 font-mono text-xs text-primary">{rule.mqttTopic}</td>
                      <td class="px-3 py-4">
                        <span
                          class={cn(
                            "rounded-md border px-2 py-1 text-xs font-semibold",
                            rule.stateTone === "success"
                              ? "border-green-200 bg-green-50 text-green-700"
                              : "border-gray-200 bg-gray-100 text-gray-600",
                          )}
                        >
                          {rule.state}
                        </span>
                      </td>
                    </tr>
                  ))}
                </tbody>
              </table>
            </div>
          </GatewaySection>
        </div>
      </div>
    </div>
  );
};

export default GatewayConfig;
