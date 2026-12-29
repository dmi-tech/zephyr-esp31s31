import { apiUrl } from "./apiUrl";
import { assertDashboardMutationAllowed } from "./boardStatus";

export const DEVICE_CONFIG_URL = apiUrl("/api/device-config");

export interface DeviceConfigOption {
  value: string;
  label: string;
}

export interface DeviceConfigInputState {
  name: string;
  state: "HIGH" | "LOW";
}

export interface DeviceConfigOutputState {
  name: string;
  enabled: boolean;
}

export interface DeviceConfigTopic {
  topic: string;
  direction: "PUB" | "SUB";
  qos: number;
}

export interface DeviceConfig {
  mini_base: {
    status: string;
    rs485_settings: {
      id: string;
      role: string;
      baud_rate: string;
      data_bits: string;
      parity: string;
      stop_bits: string;
      poll_interval_ms: number;
      slave_unit_id: number;
      protocol: string;
      tag: string;
    };
    can_canfd_settings: {
      id: string;
      mode: string;
      nominal_bitrate: string;
      data_bitrate_fd: string;
      sample_point: string;
      acceptance_filter: string;
      frame_format: string;
      termination_120_ohm: boolean;
      listen_only: boolean;
      tag: string;
    };
    ethernet_settings: {
      id: string;
      hostname: string;
      ip_mode: string;
      ip_address: string;
      subnet_mask: string;
      gateway: string;
      dns: string;
      mac: string;
      link_speed: string;
      tag: string;
    };
    digital_io_settings: {
      id: string;
      inputs: DeviceConfigInputState[];
      outputs: DeviceConfigOutputState[];
    };
    sd_card_manager: {
      id: string;
      mounted: boolean;
      capacity_used_gb: number;
      capacity_total_gb: number;
      filesystem: string;
      data_logging: string;
      web_server_sd_bridge_status: string;
      tag: string;
    };
    sht41_sensor: {
      id: string;
      enabled: boolean;
      temperature_c: number;
      humidity_percent: number;
      sampling_interval: string;
      status_text: string;
    };
  };
  mini_system: {
    status: string;
    connection_status: {
      id: string;
      wifi_ssid: string;
      signal: string;
      ip_address: string;
      gateway: string;
      mac: string;
      uptime: string;
      tag: string;
    };
    cellular_4g_lte: {
      id: string;
      apn: string;
      sim_pin: string;
      lte_band: string;
      wan_failover_priority: string;
      operator: string;
      signal_rssi: string;
      ip_address: string;
      tag: string;
    };
    rs485_settings: {
      id: string;
      role: string;
      baud_rate: string;
      parity: string;
      stop_bits: string;
      slave_unit_id: number;
      protocol: string;
      tag: string;
    };
    can_settings: {
      id: string;
      mode: string;
      bitrate: string;
      sample_point: string;
      frame_format: string;
      termination_120_ohm: boolean;
      listen_only: boolean;
      tag: string;
    };
  };
  mqtt_bridge: {
    status: string;
    connection: {
      id: string;
      broker_host: string;
      port: number;
      client_id: string;
      username: string;
      qos: string;
      keepalive_seconds: number;
      tls_ssl: boolean;
      auto_reconnect: boolean;
      tag: string;
    };
    base_topics: {
      id: string;
      topics: DeviceConfigTopic[];
    };
  };
}

export const getDeviceConfig = async (): Promise<DeviceConfig> => {
  const res = await fetch(DEVICE_CONFIG_URL);

  if (!res.ok) {
    throw new Error(`HTTP error: ${res.status} ${res.statusText}`);
  }

  const text = await res.text();
  if (!text || text.trim() === "") {
    throw new Error("Empty response from server");
  }

  return JSON.parse(text) as DeviceConfig;
};

export const updateDeviceConfig = async (
  payload: DeviceConfig,
): Promise<DeviceConfig> => {
  await assertDashboardMutationAllowed("configuration");
  const res = await fetch(DEVICE_CONFIG_URL, {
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

  try {
    return JSON.parse(text) as DeviceConfig;
  } catch {
    return payload;
  }
};
