import type { DeviceConfig } from "./deviceConfigApi";
import { apiUrl, webSocketUrl } from "./apiUrl";
import { assertDashboardMutationAllowed } from "./boardStatus";

export const DASHBOARD_TOPOLOGY_WS_URL =
  webSocketUrl("/ws-api/dashboard-topology");
export const TOPOLOGY_CONFIG_URL = apiUrl("/api/topology-config");

export interface DashboardConfigLeftChannel {
  id: string;
  route?: string;
  sensor_status: boolean;
  status: boolean;
}

export interface DashboardConfigTransport {
  type: string;
  status: boolean;
}

export interface DashboardTopologyConfig {
  gateway: { status: boolean };
  left_channels: DashboardConfigLeftChannel[];
  transports: DashboardConfigTransport[];
  serial_debug: { status: boolean };
  cloud: { status: boolean };
  monitor: { status: boolean };
}

export interface DashboardInfoSection {
  status?: string;
  [key: string]: string | number | boolean | undefined;
}

export interface DashboardCpuInfo {
  status: string;
  utilization_percent: number;
  current_speed_mhz: number;
  tasks: number;
  uptime: string;
  model: string;
  base_speed_mhz: number;
  cores: number;
  reset_reason: string;
}

export interface DashboardRamInfo {
  status: string;
  in_use_kb: number;
  usage_percent: number;
  available_kb: number;
  free_heap_kb: number;
  total_ram_kb: number;
  min_free_heap_kb: number;
  largest_block_kb: number;
  psram_detected: boolean;
}

export interface DashboardTemperatureHumidityInfo {
  status: string;
  temperature_c: number;
  humidity_percent: number;
  sensor_status: string;
}

export interface DashboardBusTrafficInfo {
  status: string;
  can_msg_per_second: number;
  can_label: string;
  rs485_poll_per_second: number;
  rs485_label: string;
}

export type DashboardStatus = "on" | "off";

export interface DashboardRuntimeLeftChannel {
  id: string;
  value?: string;
  valueInput?: string | number;
  valueOutput?: string | number;
}

export interface DashboardRuntimeTransport {
  type: string;
  ipAddress?: string;
}

export interface DashboardTopologyRuntime {
  cpu: DashboardCpuInfo;
  ram: DashboardRamInfo;
  temperature_humidity?: DashboardTemperatureHumidityInfo;
  bus_traffic?: DashboardBusTrafficInfo;
  left_channels?: DashboardRuntimeLeftChannel[];
  transports?: DashboardRuntimeTransport[];
}

export interface DashboardTopologyViewData {
  cpu: DashboardCpuInfo;
  ram: DashboardRamInfo;
  temperature_humidity: DashboardTemperatureHumidityInfo;
  bus_traffic: DashboardBusTrafficInfo;
  gateway: { status: boolean };
  left_channels: Array<
    DashboardConfigLeftChannel & {
      value?: string | number;
      valueInput?: string | number;
      valueOutput?: string | number;
    }
  >;
  transports: Array<
    DashboardConfigTransport & {
      status: boolean;
      ipAddress?: string;
    }
  >;
  serial_debug: { status: boolean };
  cloud: { status: boolean };
  monitor: { status: boolean };
}

const isTopologyConfigPayload = (
  payload: unknown,
): payload is DashboardTopologyConfig => {
  return (
    typeof payload === "object" &&
    payload !== null &&
    Array.isArray((payload as DashboardTopologyConfig).left_channels) &&
    Array.isArray((payload as DashboardTopologyConfig).transports)
  );
};

const isTopologyRuntimePayload = (
  payload: unknown,
): payload is DashboardTopologyRuntime => {
  return (
    typeof payload === "object" &&
    payload !== null &&
    typeof (payload as DashboardTopologyRuntime).cpu === "object" &&
    (payload as DashboardTopologyRuntime).cpu !== null &&
    typeof (payload as DashboardTopologyRuntime).ram === "object" &&
    (payload as DashboardTopologyRuntime).ram !== null
  );
};

export const getTopologyConfig = async (): Promise<DashboardTopologyConfig> => {
  const res = await fetch(TOPOLOGY_CONFIG_URL);
  if (!res.ok) {
    throw new Error(`HTTP error: ${res.status} ${res.statusText}`);
  }

  const text = await res.text();
  if (!text || text.trim() === "") {
    throw new Error("Empty topology config response");
  }

  const payload = JSON.parse(text);
  if (!isTopologyConfigPayload(payload)) {
    throw new Error("Invalid topology config payload");
  }

  return payload;
};

export const updateTopologyConfig = async (
  payload: DashboardTopologyConfig,
): Promise<DashboardTopologyConfig> => {
  await assertDashboardMutationAllowed("configuration");
  const res = await fetch(TOPOLOGY_CONFIG_URL, {
    method: "PUT",
    headers: {
      "Content-Type": "application/json",
      Accept: "application/json",
    },
    body: JSON.stringify(payload),
  });

  if (!res.ok) {
    throw new Error(`HTTP error: ${res.status} ${res.statusText}`);
  }

  const text = await res.text();
  if (!text || text.trim() === "") {
    return payload;
  }

  const responsePayload = JSON.parse(text);
  if (!isTopologyConfigPayload(responsePayload)) {
    return payload;
  }

  return responsePayload;
};

interface ConnectDashboardTopologyOptions {
  onMessage: (data: DashboardTopologyRuntime) => void;
  onOpen?: () => void;
  onOpenFailure?: () => void;
  onError?: (error: Event) => void;
  timeout?: number;
}

export const connectDashboardTopology = ({
  onMessage,
  onOpen,
  onOpenFailure,
  onError,
  timeout = 2500,
}: ConnectDashboardTopologyOptions) => {
  let opened = false;
  let settledOpenFailure = false;

  const ws = new WebSocket(DASHBOARD_TOPOLOGY_WS_URL);

  const resolveOpenFailure = () => {
    if (opened || settledOpenFailure) return;
    settledOpenFailure = true;
    onOpenFailure?.();
  };

  const timeoutId = window.setTimeout(() => {
    resolveOpenFailure();
    ws.close();
  }, timeout);

  ws.onopen = () => {
    opened = true;
    window.clearTimeout(timeoutId);
    onOpen?.();
  };

  ws.onmessage = (event) => {
    try {
      const payload = JSON.parse(event.data);
      if (!isTopologyRuntimePayload(payload)) {
        throw new Error("Unexpected dashboard topology runtime payload shape");
      }
      onMessage(payload);
    } catch (error) {
      console.error(
        "Failed to parse dashboard topology runtime payload:",
        error,
      );
      onOpenFailure?.();
    }
  };

  ws.onerror = (error) => {
    onError?.(error);
    resolveOpenFailure();
  };

  ws.onclose = () => {
    window.clearTimeout(timeoutId);
    if (opened) onOpenFailure?.();
    else resolveOpenFailure();
  };

  return ws;
};

export const mergeTopologyData = (
  config: DashboardTopologyConfig,
  deviceConfig: DeviceConfig | null,
  runtime: DashboardTopologyRuntime,
): DashboardTopologyViewData => {
  const baseRs485Baud = deviceConfig?.mini_base.rs485_settings.baud_rate;
  const baseCanBitrate = deviceConfig?.mini_base.can_canfd_settings.nominal_bitrate;
  const ioInputCount = deviceConfig?.mini_base.digital_io_settings.inputs.filter(
    (input) => input.state === "HIGH",
  ).length;
  const ioOutputCount = deviceConfig?.mini_base.digital_io_settings.outputs.filter(
    (output) => output.enabled,
  ).length;
  const deviceChannelValues = {
    CAN: baseCanBitrate,
    RS485: baseRs485Baud,
    IO: {
      input: ioInputCount,
      output: ioOutputCount,
    },
  };
  const deviceTransportIps = {
    "4g": deviceConfig?.mini_system.cellular_4g_lte.ip_address,
    wifi: deviceConfig?.mini_system.connection_status.ip_address,
    ethernet: deviceConfig?.mini_base.ethernet_settings.ip_address,
  };
  const runtimeChannels = new Map(
    (runtime.left_channels ?? []).map((channel) => [channel.id, channel]),
  );
  const runtimeTransports = new Map(
    (runtime.transports ?? []).map((transport) => [
      transport.type.toLowerCase(),
      transport,
    ]),
  );
  return {
    cpu: runtime.cpu,
    ram: runtime.ram,
    temperature_humidity:
      runtime.temperature_humidity ??
      { status: "unavailable", temperature_c: null, humidity_percent: null, sensor_status: "unavailable" },
    bus_traffic:
      runtime.bus_traffic ?? { status: "unavailable", can_msg_per_second: null,
        rs485_poll_per_second: null, can_label: "Unavailable", rs485_label: "Unavailable" },
    gateway: config.gateway,
    left_channels: config.left_channels.map((channel) => {
      const runtimeChannel = runtimeChannels.get(channel.id);
      const deviceValue =
        channel.id === "CAN"
          ? deviceChannelValues.CAN
          : channel.id === "RS485"
            ? deviceChannelValues.RS485
            : undefined;
      const deviceIoValue =
        channel.id === "IO" ? deviceChannelValues.IO : undefined;
      return {
        ...channel,
        value: runtimeChannel?.value ?? deviceValue,
        valueInput: runtimeChannel?.valueInput ?? deviceIoValue?.input,
        valueOutput: runtimeChannel?.valueOutput ?? deviceIoValue?.output,
      };
    }),
    transports: config.transports.map((transport) => {
      const runtimeTransport = runtimeTransports.get(
        transport.type.toLowerCase(),
      );
      return {
        ...transport,
        ipAddress:
          runtimeTransport?.ipAddress ??
          deviceTransportIps[
            transport.type.toLowerCase() as keyof typeof deviceTransportIps
          ],
      };
    }),
    serial_debug: config.serial_debug,
    cloud: config.cloud,
    monitor: config.monitor,
  };
};
