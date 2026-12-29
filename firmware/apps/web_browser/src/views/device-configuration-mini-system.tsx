import type { DeviceConfig } from "../service/deviceConfigApi";
import {
  BoardHeader,
  Field,
  KeyValue,
  LayoutGrid,
  SectionCard,
  inputClass,
  selectClass,
  type UpdateSectionField,
} from "./device-configuration-shared";

export const MiniSystemSection = ({
  config,
  updateSectionField,
}: {
  config: DeviceConfig["mini_system"];
  updateSectionField: UpdateSectionField;
}) => (
  <section class="rounded-2xl p-5 md:p-0 flex flex-col gap-4">
    <div class="rounded-2xl border border-gray-200 bg-white p-4 md:p-5">
      <BoardHeader
        icon="🧠"
        title="Mini System on Module"
        subtitle="Connectivity and compute - Wi-Fi - 4G / LTE - RS485 - CAN"
        status={config.status}
      />

      <div class="mt-4">
        <LayoutGrid>
          <SectionCard
            title="Connection Status"
            badge={config.connection_status.tag}
          >
            <Field label="ID">
              <input
                class={inputClass}
                value={config.connection_status.id}
                onInput={(e) =>
                  updateSectionField(
                    "mini_system",
                    "connection_status",
                    "id",
                    e.currentTarget.value,
                  )
                }
              />
            </Field>
            <div class="mt-3">
              <KeyValue
                label="Wi-Fi SSID"
                value={config.connection_status.wifi_ssid}
              />
              <KeyValue
                label="Signal"
                value={config.connection_status.signal}
              />
              <KeyValue
                label="IP Address"
                value={config.connection_status.ip_address}
              />
              <KeyValue
                label="Gateway"
                value={config.connection_status.gateway}
              />
              <KeyValue label="MAC" value={config.connection_status.mac} />
              <KeyValue
                label="Uptime"
                value={config.connection_status.uptime}
              />
            </div>
          </SectionCard>

          <SectionCard
            title="Cellular (4G / LTE)"
            badge={config.cellular_4g_lte.tag}
          >
            <div class="grid grid-cols-1 gap-4 md:grid-cols-2">
              <Field label="ID">
                <input
                  class={inputClass}
                  value={config.cellular_4g_lte.id}
                  onInput={(e) =>
                    updateSectionField(
                      "mini_system",
                      "cellular_4g_lte",
                      "id",
                      e.currentTarget.value,
                    )
                  }
                />
              </Field>
              <Field label="APN">
                <input
                  class={inputClass}
                  value={config.cellular_4g_lte.apn}
                  onInput={(e) =>
                    updateSectionField(
                      "mini_system",
                      "cellular_4g_lte",
                      "apn",
                      e.currentTarget.value,
                    )
                  }
                />
              </Field>
              <Field label="SIM PIN">
                <input
                  class={inputClass}
                  value={config.cellular_4g_lte.sim_pin}
                  onInput={(e) =>
                    updateSectionField(
                      "mini_system",
                      "cellular_4g_lte",
                      "sim_pin",
                      e.currentTarget.value,
                    )
                  }
                />
              </Field>
              <Field label="LTE Band">
                <select
                  class={selectClass}
                  value={config.cellular_4g_lte.lte_band}
                  onChange={(e) =>
                    updateSectionField(
                      "mini_system",
                      "cellular_4g_lte",
                      "lte_band",
                      e.currentTarget.value,
                    )
                  }
                >
                  <option>Auto</option>
                  <option>B1</option>
                  <option>B3</option>
                  <option>B7</option>
                  <option>B8</option>
                </select>
              </Field>
              <Field label="WAN Failover Priority">
                <select
                  class={selectClass}
                  value={config.cellular_4g_lte.wan_failover_priority}
                  onChange={(e) =>
                    updateSectionField(
                      "mini_system",
                      "cellular_4g_lte",
                      "wan_failover_priority",
                      e.currentTarget.value,
                    )
                  }
                >
                  <option>{"4G -> Ethernet"}</option>
                  <option>{"Ethernet -> 4G"}</option>
                </select>
              </Field>
              <Field label="Operator">
                <input
                  class={inputClass}
                  value={config.cellular_4g_lte.operator}
                  onInput={(e) =>
                    updateSectionField(
                      "mini_system",
                      "cellular_4g_lte",
                      "operator",
                      e.currentTarget.value,
                    )
                  }
                />
              </Field>
              <Field label="Signal (RSSI)">
                <input
                  class={inputClass}
                  value={config.cellular_4g_lte.signal_rssi}
                  onInput={(e) =>
                    updateSectionField(
                      "mini_system",
                      "cellular_4g_lte",
                      "signal_rssi",
                      e.currentTarget.value,
                    )
                  }
                />
              </Field>
              <Field label="IP Address">
                <input
                  class={inputClass}
                  value={config.cellular_4g_lte.ip_address}
                  onInput={(e) =>
                    updateSectionField(
                      "mini_system",
                      "cellular_4g_lte",
                      "ip_address",
                      e.currentTarget.value,
                    )
                  }
                />
              </Field>
            </div>
          </SectionCard>

          <SectionCard title="RS485 Settings" badge={config.rs485_settings.tag}>
            <div class="grid grid-cols-1 gap-4 md:grid-cols-2">
              <Field label="ID">
                <input
                  class={inputClass}
                  value={config.rs485_settings.id}
                  onInput={(e) =>
                    updateSectionField(
                      "mini_system",
                      "rs485_settings",
                      "id",
                      e.currentTarget.value,
                    )
                  }
                />
              </Field>
              <Field label="Role">
                <select
                  class={selectClass}
                  value={config.rs485_settings.role}
                  onChange={(e) =>
                    updateSectionField(
                      "mini_system",
                      "rs485_settings",
                      "role",
                      e.currentTarget.value,
                    )
                  }
                >
                  <option>Master</option>
                  <option>Slave</option>
                </select>
              </Field>
              <Field label="Baud Rate">
                <select
                  class={selectClass}
                  value={config.rs485_settings.baud_rate}
                  onChange={(e) =>
                    updateSectionField(
                      "mini_system",
                      "rs485_settings",
                      "baud_rate",
                      e.currentTarget.value,
                    )
                  }
                >
                  <option>9600</option>
                  <option>19200</option>
                  <option>57600</option>
                  <option>115200</option>
                </select>
              </Field>
              <Field label="Parity">
                <select
                  class={selectClass}
                  value={config.rs485_settings.parity}
                  onChange={(e) =>
                    updateSectionField(
                      "mini_system",
                      "rs485_settings",
                      "parity",
                      e.currentTarget.value,
                    )
                  }
                >
                  <option>None</option>
                  <option>Even</option>
                  <option>Odd</option>
                </select>
              </Field>
              <Field label="Stop Bits">
                <select
                  class={selectClass}
                  value={config.rs485_settings.stop_bits}
                  onChange={(e) =>
                    updateSectionField(
                      "mini_system",
                      "rs485_settings",
                      "stop_bits",
                      e.currentTarget.value,
                    )
                  }
                >
                  <option>1</option>
                  <option>2</option>
                </select>
              </Field>
              <Field label="Slave / Unit ID">
                <input
                  class={inputClass}
                  type="number"
                  value={config.rs485_settings.slave_unit_id}
                  onInput={(e) =>
                    updateSectionField(
                      "mini_system",
                      "rs485_settings",
                      "slave_unit_id",
                      Number(e.currentTarget.value),
                    )
                  }
                />
              </Field>
              <Field label="Protocol">
                <select
                  class={selectClass}
                  value={config.rs485_settings.protocol}
                  onChange={(e) =>
                    updateSectionField(
                      "mini_system",
                      "rs485_settings",
                      "protocol",
                      e.currentTarget.value,
                    )
                  }
                >
                  <option>Modbus RTU</option>
                  <option>Raw</option>
                </select>
              </Field>
            </div>
          </SectionCard>

          <SectionCard title="CAN Settings" badge={config.can_settings.tag}>
            <div class="grid grid-cols-1 gap-4 md:grid-cols-2">
              <Field label="ID">
                <input
                  class={inputClass}
                  value={config.can_settings.id}
                  onInput={(e) =>
                    updateSectionField(
                      "mini_system",
                      "can_settings",
                      "id",
                      e.currentTarget.value,
                    )
                  }
                />
              </Field>
              <Field label="Mode">
                <select
                  class={selectClass}
                  value={config.can_settings.mode}
                  onChange={(e) =>
                    updateSectionField(
                      "mini_system",
                      "can_settings",
                      "mode",
                      e.currentTarget.value,
                    )
                  }
                >
                  <option>Classic CAN</option>
                  <option>CAN-FD</option>
                </select>
              </Field>
              <Field label="Bitrate">
                <select
                  class={selectClass}
                  value={config.can_settings.bitrate}
                  onChange={(e) =>
                    updateSectionField(
                      "mini_system",
                      "can_settings",
                      "bitrate",
                      e.currentTarget.value,
                    )
                  }
                >
                  <option>250 kbit/s</option>
                  <option>500 kbit/s</option>
                  <option>1 Mbit/s</option>
                </select>
              </Field>
              <Field label="Sample Point">
                <input
                  class={inputClass}
                  value={config.can_settings.sample_point}
                  onInput={(e) =>
                    updateSectionField(
                      "mini_system",
                      "can_settings",
                      "sample_point",
                      e.currentTarget.value,
                    )
                  }
                />
              </Field>
              <Field label="Frame Format">
                <select
                  class={selectClass}
                  value={config.can_settings.frame_format}
                  onChange={(e) =>
                    updateSectionField(
                      "mini_system",
                      "can_settings",
                      "frame_format",
                      e.currentTarget.value,
                    )
                  }
                >
                  <option>Standard (11-bit)</option>
                  <option>Extended (29-bit)</option>
                </select>
              </Field>
              <Field label="120 Ohm Termination">
                <select
                  class={selectClass}
                  value={
                    config.can_settings.termination_120_ohm ? "true" : "false"
                  }
                  onChange={(e) =>
                    updateSectionField(
                      "mini_system",
                      "can_settings",
                      "termination_120_ohm",
                      e.currentTarget.value === "true",
                    )
                  }
                >
                  <option value="true">Enabled</option>
                  <option value="false">Disabled</option>
                </select>
              </Field>
              <Field label="Listen-only">
                <select
                  class={selectClass}
                  value={config.can_settings.listen_only ? "true" : "false"}
                  onChange={(e) =>
                    updateSectionField(
                      "mini_system",
                      "can_settings",
                      "listen_only",
                      e.currentTarget.value === "true",
                    )
                  }
                >
                  <option value="false">Off</option>
                  <option value="true">On</option>
                </select>
              </Field>
            </div>
          </SectionCard>
        </LayoutGrid>
      </div>
    </div>
  </section>
);
