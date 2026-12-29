import type { FunctionComponent } from "preact";
import { Fragment } from "preact";
import { useEffect, useRef, useState } from "preact/hooks";
import { DashboardFullTopology } from "../components/dashboard/DashboardFullTopology";
import {
  getDeviceConfig,
  type DeviceConfig,
} from "../service/deviceConfigApi";
import {
  connectDashboardTopology,
  getTopologyConfig,
  mergeTopologyData,
  type DashboardTopologyRuntime,
  type DashboardTopologyViewData,
  type DashboardTopologyConfig,
} from "../service/dashboardTopologyApi";
import { UI_RULES, cn } from "../ui/ui-rules";
import { useIsMobile } from "../utils/useMediaQuery";

interface DashboardProps {
  sidebarExpanded?: boolean;
}

interface InfoCard {
  variant: "details";
  icon: string;
  title: string;
  status: string;
  statusClass: string;
  leftFields: Array<{
    label: string;
    value: string;
  }>;
  rightFields: Array<{ label: string; value: string }>;
}

interface MetricCard {
  variant: "metrics";
  icon: string;
  title: string;
  status: string;
  statusClass: string;
  metrics: Array<{
    label: string;
    value: string;
    unit?: string;
    description?: string;
  }>;
}

type OverviewCard = InfoCard | MetricCard;

const toDisplayValue = (value: string | number | undefined) =>
  value === undefined || value === null || (typeof value === "number" && !Number.isFinite(value)) ? "Unavailable" : String(value);

const formatDecimalValue = (value: number | undefined, digits: number = 1) =>
  typeof value !== "number" || !Number.isFinite(value) ? "Unavailable" : value.toFixed(digits);

const statusClass = (status: string, available: string) =>
  !status || /unavailable|unknown|unsupported/i.test(status)
    ? "text-gray-500 bg-gray-100" : available;

const buildInfoCards = (
  topology: DashboardTopologyViewData,
): OverviewCard[] => [
  {
    variant: "details",
    icon: "🖥️",
    title: "CPU",
    status: toDisplayValue(topology.cpu.status),
    statusClass: statusClass(topology.cpu.status, "text-emerald-700 bg-emerald-50"),
    leftFields: [
      {
        label: "Utilization",
        value: toDisplayValue(topology.cpu.utilization_percent),
      },
      {
        label: "Current speed",
        value: toDisplayValue(topology.cpu.current_speed_mhz),
      },
      { label: "Tasks", value: toDisplayValue(topology.cpu.tasks) },
      { label: "Uptime", value: toDisplayValue(topology.cpu.uptime) },
    ],
    rightFields: [
      { label: "Model", value: toDisplayValue(topology.cpu.model) },
      {
        label: "Base speed",
        value: toDisplayValue(topology.cpu.base_speed_mhz),
      },
      { label: "Cores", value: toDisplayValue(topology.cpu.cores) },
      {
        label: "Reset reason",
        value: toDisplayValue(topology.cpu.reset_reason),
      },
    ],
  },
  {
    variant: "details",
    icon: "💾",
    title: "RAM",
    status: toDisplayValue(topology.ram.status),
    statusClass: statusClass(topology.ram.status, "text-sky-700 bg-sky-50"),
    leftFields: [
      { label: "In use", value: toDisplayValue(topology.ram.in_use_kb) },
      { label: "Usage", value: toDisplayValue(topology.ram.usage_percent) },
      { label: "Available", value: toDisplayValue(topology.ram.available_kb) },
      { label: "Free heap", value: toDisplayValue(topology.ram.free_heap_kb) },
    ],
    rightFields: [
      { label: "Total RAM", value: toDisplayValue(topology.ram.total_ram_kb) },
      {
        label: "Min free heap",
        value: toDisplayValue(topology.ram.min_free_heap_kb),
      },
      {
        label: "Largest block",
        value: toDisplayValue(topology.ram.largest_block_kb),
      },
      { label: "PSRAM", value: typeof topology.ram.psram_detected === "boolean" ? (topology.ram.psram_detected ? "Yes" : "No") : "Unavailable" },
    ],
  },
  {
    variant: "metrics",
    icon: "🌡",
    title: "Temperature / Humidity",
    status: toDisplayValue(topology.temperature_humidity.status),
    statusClass: statusClass(topology.temperature_humidity.status, "text-orange-700 bg-orange-50"),
    metrics: [
      {
        label: "Temperature",
        value: formatDecimalValue(topology.temperature_humidity.temperature_c),
        unit: "°C",
      },
      {
        label: "Humidity",
        value: formatDecimalValue(
          topology.temperature_humidity.humidity_percent,
          0,
        ),
        unit: "%RH",
      },
    ],
  },
  {
    variant: "metrics",
    icon: "⇆",
    title: "Bus Traffic",
    status: toDisplayValue(topology.bus_traffic.status).toLowerCase(),
    statusClass: statusClass(topology.bus_traffic.status, "text-teal-700 bg-teal-50"),
    metrics: [
      {
        label: "CAN",
        value: toDisplayValue(topology.bus_traffic.can_msg_per_second),
        unit: "msg/s",
        description: toDisplayValue(topology.bus_traffic.can_label),
      },
      {
        label: "RS485",
        value: toDisplayValue(topology.bus_traffic.rs485_poll_per_second),
        unit: "poll/s",
        description: toDisplayValue(topology.bus_traffic.rs485_label),
      },
    ],
  },
];

const InfoOverviewCard: FunctionComponent<OverviewCard> = (card) => {
  if (card.variant === "metrics") {
    return (
      <section class={cn(UI_RULES.layout.section, "h-full p-4 md:p-5")}>
        <div class="flex items-start justify-between gap-3">
          <h2 class="flex items-center gap-2 text-[1.6rem] font-semibold leading-none text-gray-900">
            <span class="text-[1.05rem] leading-none text-primary">
              {card.icon}
            </span>
            <span>{card.title}</span>
          </h2>
          <span
            class={cn(
              UI_RULES.text.textPrimary,
              "rounded-full px-2.5 py-1 text-[11px] font-semibold capitalize",
              card.statusClass,
            )}
          >
            {card.status}
          </span>
        </div>

        <div
          class={cn(
            "mt-5 grid gap-6",
            card.metrics.length > 1 ? "md:grid-cols-2" : "grid-cols-1",
          )}
        >
          {card.metrics.map((metric) => (
            <div key={metric.label} class="min-w-0">
              <p class="text-sm text-gray-500">{metric.label}</p>
              <div class="mt-2 flex items-end gap-2">
                <p class="text-[2.5rem] font-semibold leading-none text-gray-900">
                  {metric.value}
                </p>
                {metric.unit ? (
                  <span class="pb-1 text-sm font-medium text-gray-500">
                    {metric.unit}
                  </span>
                ) : null}
              </div>
              {metric.description ? (
                <p class="mt-3 text-sm text-gray-500">{metric.description}</p>
              ) : null}
            </div>
          ))}
        </div>
      </section>
    );
  }

  return (
    <section class={cn(UI_RULES.layout.section, "h-full p-4 md:p-5")}>
      <div class="flex items-start justify-between gap-3">
        <h2 class="flex items-center gap-2 text-[1.6rem] font-semibold leading-none text-gray-900">
          <span class="text-[1.05rem] leading-none text-primary">
            {card.icon}
          </span>
          <span>{card.title}</span>
        </h2>
        <span
          class={cn(
            UI_RULES.text.textPrimary,
            "rounded-full px-2.5 py-1 text-[11px] font-semibold",
            card.statusClass,
          )}
        >
          {card.status}
        </span>
      </div>

      <div class="mt-5 grid grid-cols-[minmax(0,1.15fr)_minmax(0,1fr)] gap-4">
        <div class="grid grid-cols-2 gap-x-5 gap-y-4">
          {card.leftFields.map((field) => (
            <div key={field.label}>
              <p class="text-sm text-gray-500">{field.label}</p>
              <p class="mt-1 text-[1.65rem] font-medium leading-none text-gray-900">
                {field.value}
              </p>
            </div>
          ))}
        </div>

        <div class="space-y-1.5 border-l border-gray-200 pl-4">
          {card.rightFields.map((field) => (
            <div
              key={field.label}
              class="flex items-start justify-between gap-3"
            >
              <span class="text-sm text-gray-500">{field.label}:</span>
              <span class="text-right text-sm font-medium text-gray-900">
                {field.value}
              </span>
            </div>
          ))}
        </div>
      </div>
    </section>
  );
};

const LoadingCard = ({ title }: { title: string }) => (
  <section class={cn(UI_RULES.layout.section, "h-full p-4 md:p-5")}>
    <div class="flex items-start justify-between gap-3">
      <h2 class="flex items-center gap-2 text-[1.6rem] font-semibold leading-none text-gray-900">
        <span class="text-[1.05rem] leading-none text-primary">
          {title === "CPU"
            ? "🖥️"
            : title === "RAM"
              ? "💾"
              : title === "Temperature / Humidity"
                ? "🌡"
                : "⇆"}
        </span>
        <span>{title}</span>
      </h2>
      <span class="rounded-full bg-gray-100 px-2.5 py-1 text-[11px] font-semibold text-gray-500">
        Connecting...
      </span>
    </div>

    <div class="mt-5 grid grid-cols-[minmax(0,1.15fr)_minmax(0,1fr)] gap-4">
      <div class="grid grid-cols-2 gap-x-5 gap-y-4">
        {Array.from({ length: 4 }).map((_, index) => (
          <div key={`${title}-left-${index}`}>
            <div class="h-4 w-20 animate-pulse rounded bg-gray-200" />
            <div class="mt-2 h-8 w-24 animate-pulse rounded bg-gray-100" />
          </div>
        ))}
      </div>

      <div class="space-y-2 border-l border-gray-200 pl-4">
        {Array.from({ length: 4 }).map((_, index) => (
          <div
            key={`${title}-right-${index}`}
            class="flex items-start justify-between gap-3"
          >
            <div class="h-4 w-24 animate-pulse rounded bg-gray-200" />
            <div class="h-4 w-16 animate-pulse rounded bg-gray-100" />
          </div>
        ))}
      </div>
    </div>
  </section>
);

export const Dashboard = ({ sidebarExpanded = false }: DashboardProps) => {
  const isMobile = useIsMobile();
  const [deviceConfig, setDeviceConfig] = useState<DeviceConfig | null>(null);
  const [topologyConfig, setTopologyConfig] = useState<DashboardTopologyConfig | null>(null);
  const [topologyRuntime, setTopologyRuntime] =
    useState<DashboardTopologyRuntime | null>(null);
  const [topologyData, setTopologyData] =
    useState<DashboardTopologyViewData | null>(null);
  const [isTopologyLoading, setIsTopologyLoading] = useState(true);
  const [deviceConfigError, setDeviceConfigError] = useState<string | null>(
    null,
  );
  const [topologyRuntimeError, setTopologyRuntimeError] = useState<
    string | null
  >(null);
  const isMountedRef = useRef(true);

  useEffect(() => {
    return () => {
      isMountedRef.current = false;
    };
  }, []);

  useEffect(() => {
    let cancelled = false;

    const loadDeviceConfig = async () => {
      try {
        const [config, topology] = await Promise.all([getDeviceConfig(), getTopologyConfig()]);
        if (cancelled || !isMountedRef.current) return;
        setDeviceConfig(config);
        setTopologyConfig(topology);
        setDeviceConfigError(null);
      } catch (error) {
        console.error("Failed to load device config:", error);
        if (cancelled || !isMountedRef.current) return;
        setDeviceConfig(null);
        setTopologyConfig(null);
        setDeviceConfigError("Hardware topology configuration is unavailable. Only reported runtime metrics are shown.");
      }
    };

    loadDeviceConfig();

    const markRuntimeUnavailable = () => {
      if (cancelled || !isMountedRef.current) return;
      setTopologyRuntime(null);
      setTopologyData(null);
      setIsTopologyLoading(false);
      setTopologyRuntimeError("Live dashboard data is unavailable. No example telemetry is shown.");
    };

    const ws = connectDashboardTopology({
      onMessage: (data) => {
        if (cancelled || !isMountedRef.current) return;
        setTopologyRuntime(data);
        setTopologyRuntimeError(null);
      },
      onOpen: () => {
        if (cancelled || !isMountedRef.current) return;
        setTopologyRuntimeError(null);
      },
      onOpenFailure: markRuntimeUnavailable,
      onError: (error) => {
        console.error("Dashboard topology WebSocket error:", error);
      },
    });

    return () => {
      cancelled = true;
      if (
        ws.readyState === WebSocket.OPEN ||
        ws.readyState === WebSocket.CONNECTING
      ) {
        ws.close();
      }
    };
  }, []);

  useEffect(() => {
    if (!topologyRuntime) { setTopologyData(null); return; }
    setTopologyData(
      mergeTopologyData(
        topologyConfig ?? { gateway: {status: null}, left_channels: [], transports: [],
          serial_debug: {status: null}, cloud: {status: null}, monitor: {status: null} },
        deviceConfig,
        topologyRuntime,
      ),
    );
    setIsTopologyLoading(false);
  }, [topologyRuntime, deviceConfig, topologyConfig]);

  const infoCards = topologyData ? buildInfoCards(topologyData) : [];
  const topologyAlerts = [deviceConfigError, topologyRuntimeError].filter(
    Boolean,
  ) as string[];
  const topologyAlertMessage =
    topologyAlerts.length > 0 ? `${topologyAlerts.join(" ")}` : null;
  const overviewCards = topologyData
    ? infoCards.map((card) => <InfoOverviewCard key={card.title} {...card} />)
    : ["CPU", "RAM", "Temperature / Humidity", "Bus Traffic"].map((title) => (
        <Fragment key={title}>
          {isTopologyLoading ? <LoadingCard title={title} /> :
            <section class={cn(UI_RULES.layout.section, "p-4")}><h2>{title}</h2><p class="text-gray-500">Unavailable</p></section>}
        </Fragment>
      ));

  return (
    <div class="flex h-full w-full flex-col">
      <div
        class={`bg-white border-b border-gray-300 w-full h-20 flex items-center ${sidebarExpanded ? UI_RULES.header.paddingExpanded : UI_RULES.header.paddingCollapsed}`}
      >
        <h1 class="w-full px-4 text-center text-xl font-semibold text-gray-900 md:px-6 md:!text-left">
          Dashboard
        </h1>
      </div>

      <div
        class={cn(UI_RULES.layout.pageWrapper, "items-start overflow-y-auto")}
      >
        <div
          class={cn(
            "min-h-full w-full space-y-4 pb-4",
            isMobile ? UI_RULES.layout.pageContentMobile : "p-5",
          )}
        >
          {topologyAlertMessage ? (
            <div class="rounded-md bg-amber-50 px-3 py-2 text-sm text-amber-700">
              {topologyAlertMessage}
            </div>
          ) : null}

          <div class="grid grid-cols-1 gap-3 lg:grid-cols-2">
            {overviewCards}
          </div>

          {topologyData && topologyConfig && deviceConfig ? (
            <DashboardFullTopology topology={topologyData} />
          ) : (
            <section class="rounded-xl border border-gray-200 bg-white p-4 md:p-5">
              <h2 class="text-[1.6rem] font-semibold leading-none text-gray-900">
                Full Connection Diagram
              </h2>
              <p class="mt-4 text-sm text-gray-500">{isTopologyLoading ? "Waiting for board evidence..." : "Topology unavailable: the board has not reported a hardware configuration."}</p>
            </section>
          )}
        </div>
      </div>
    </div>
  );
};

export default Dashboard;
