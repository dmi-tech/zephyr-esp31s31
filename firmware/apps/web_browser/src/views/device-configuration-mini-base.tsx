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

export const MiniBaseSection = ({
  config,
  updateSectionField,
  updateDigitalInputState,
  updateDigitalOutput,
}: {
  config: DeviceConfig["mini_base"];
  updateSectionField: UpdateSectionField;
  updateDigitalInputState: (index: number, state: "HIGH" | "LOW") => void;
  updateDigitalOutput: (index: number, enabled: boolean) => void;
}) => (
  <section class="rounded-2xl p-5 md:p-0 flex flex-col gap-4">
    <div class="rounded-2xl border border-gray-200 bg-white p-4 md:p-5">
      <BoardHeader
        icon="🧱"
        title="Mini Base Board"
        subtitle="Physical interfaces - RS485 - CAN-FD - Ethernet - Digital I/O - SD Card - SHT41"
        status={config.status}
      />

      <div class="mt-4">
        <LayoutGrid>
          <SectionCard title="RS485 Settings" badge={config.rs485_settings.tag}>
            <div class="grid grid-cols-1 gap-4 md:grid-cols-2">
              <Field label="ID">
                <input
                  class={inputClass}
                  value={config.rs485_settings.id}
                  onInput={(e) =>
                    updateSectionField(
                      "mini_base",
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
                      "mini_base",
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
                      "mini_base",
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
              <Field label="Data Bits">
                <select
                  class={selectClass}
                  value={config.rs485_settings.data_bits}
                  onChange={(e) =>
                    updateSectionField(
                      "mini_base",
                      "rs485_settings",
                      "data_bits",
                      e.currentTarget.value,
                    )
                  }
                >
                  <option>7</option>
                  <option>8</option>
                </select>
              </Field>
              <Field label="Parity">
                <select
                  class={selectClass}
                  value={config.rs485_settings.parity}
                  onChange={(e) =>
                    updateSectionField(
                      "mini_base",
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
                      "mini_base",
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
              <Field label="Poll Interval (ms)">
                <input
                  class={inputClass}
                  type="number"
                  value={config.rs485_settings.poll_interval_ms}
                  onInput={(e) =>
                    updateSectionField(
                      "mini_base",
                      "rs485_settings",
                      "poll_interval_ms",
                      Number(e.currentTarget.value),
                    )
                  }
                />
              </Field>
              <Field label="Slave / Unit ID">
                <input
                  class={inputClass}
                  type="number"
                  value={config.rs485_settings.slave_unit_id}
                  onInput={(e) =>
                    updateSectionField(
                      "mini_base",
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
                      "mini_base",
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

          <SectionCard
            title="CAN / CAN-FD Settings"
            badge={config.can_canfd_settings.tag}
          >
            <div class="grid grid-cols-1 gap-4 md:grid-cols-2">
              <Field label="ID">
                <input
                  class={inputClass}
                  value={config.can_canfd_settings.id}
                  onInput={(e) =>
                    updateSectionField(
                      "mini_base",
                      "can_canfd_settings",
                      "id",
                      e.currentTarget.value,
                    )
                  }
                />
              </Field>
              <Field label="Mode">
                <select
                  class={selectClass}
                  value={config.can_canfd_settings.mode}
                  onChange={(e) =>
                    updateSectionField(
                      "mini_base",
                      "can_canfd_settings",
                      "mode",
                      e.currentTarget.value,
                    )
                  }
                >
                  <option>Classic CAN</option>
                  <option>CAN-FD</option>
                </select>
              </Field>
              <Field label="Nominal Bitrate">
                <select
                  class={selectClass}
                  value={config.can_canfd_settings.nominal_bitrate}
                  onChange={(e) =>
                    updateSectionField(
                      "mini_base",
                      "can_canfd_settings",
                      "nominal_bitrate",
                      e.currentTarget.value,
                    )
                  }
                >
                  <option>250 kbit/s</option>
                  <option>500 kbit/s</option>
                  <option>1 Mbit/s</option>
                </select>
              </Field>
              <Field label="Data Bitrate (FD)">
                <select
                  class={selectClass}
                  value={config.can_canfd_settings.data_bitrate_fd}
                  onChange={(e) =>
                    updateSectionField(
                      "mini_base",
                      "can_canfd_settings",
                      "data_bitrate_fd",
                      e.currentTarget.value,
                    )
                  }
                >
                  <option>1 Mbit/s</option>
                  <option>2 Mbit/s</option>
                  <option>5 Mbit/s</option>
                </select>
              </Field>
              <Field label="Sample Point">
                <input
                  class={inputClass}
                  value={config.can_canfd_settings.sample_point}
                  onInput={(e) =>
                    updateSectionField(
                      "mini_base",
                      "can_canfd_settings",
                      "sample_point",
                      e.currentTarget.value,
                    )
                  }
                />
              </Field>
              <Field label="Acceptance Filter">
                <input
                  class={inputClass}
                  value={config.can_canfd_settings.acceptance_filter}
                  onInput={(e) =>
                    updateSectionField(
                      "mini_base",
                      "can_canfd_settings",
                      "acceptance_filter",
                      e.currentTarget.value,
                    )
                  }
                />
              </Field>
              <Field label="Frame Format">
                <select
                  class={selectClass}
                  value={config.can_canfd_settings.frame_format}
                  onChange={(e) =>
                    updateSectionField(
                      "mini_base",
                      "can_canfd_settings",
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
                    config.can_canfd_settings.termination_120_ohm
                      ? "true"
                      : "false"
                  }
                  onChange={(e) =>
                    updateSectionField(
                      "mini_base",
                      "can_canfd_settings",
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
                  value={
                    config.can_canfd_settings.listen_only ? "true" : "false"
                  }
                  onChange={(e) =>
                    updateSectionField(
                      "mini_base",
                      "can_canfd_settings",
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

          <SectionCard
            title="Ethernet Settings"
            badge={config.ethernet_settings.tag}
          >
            <div class="grid grid-cols-1 gap-4 md:grid-cols-2">
              <Field label="ID">
                <input
                  class={inputClass}
                  value={config.ethernet_settings.id}
                  onInput={(e) =>
                    updateSectionField(
                      "mini_base",
                      "ethernet_settings",
                      "id",
                      e.currentTarget.value,
                    )
                  }
                />
              </Field>
              <Field label="Hostname">
                <input
                  class={inputClass}
                  value={config.ethernet_settings.hostname}
                  onInput={(e) =>
                    updateSectionField(
                      "mini_base",
                      "ethernet_settings",
                      "hostname",
                      e.currentTarget.value,
                    )
                  }
                />
              </Field>
              <Field label="IP Mode">
                <select
                  class={selectClass}
                  value={config.ethernet_settings.ip_mode}
                  onChange={(e) =>
                    updateSectionField(
                      "mini_base",
                      "ethernet_settings",
                      "ip_mode",
                      e.currentTarget.value,
                    )
                  }
                >
                  <option>Static</option>
                  <option>DHCP</option>
                </select>
              </Field>
              <Field label="IP Address">
                <input
                  class={inputClass}
                  value={config.ethernet_settings.ip_address}
                  onInput={(e) =>
                    updateSectionField(
                      "mini_base",
                      "ethernet_settings",
                      "ip_address",
                      e.currentTarget.value,
                    )
                  }
                />
              </Field>
              <Field label="Subnet Mask">
                <input
                  class={inputClass}
                  value={config.ethernet_settings.subnet_mask}
                  onInput={(e) =>
                    updateSectionField(
                      "mini_base",
                      "ethernet_settings",
                      "subnet_mask",
                      e.currentTarget.value,
                    )
                  }
                />
              </Field>
              <Field label="Gateway">
                <input
                  class={inputClass}
                  value={config.ethernet_settings.gateway}
                  onInput={(e) =>
                    updateSectionField(
                      "mini_base",
                      "ethernet_settings",
                      "gateway",
                      e.currentTarget.value,
                    )
                  }
                />
              </Field>
              <Field label="DNS">
                <input
                  class={inputClass}
                  value={config.ethernet_settings.dns}
                  onInput={(e) =>
                    updateSectionField(
                      "mini_base",
                      "ethernet_settings",
                      "dns",
                      e.currentTarget.value,
                    )
                  }
                />
              </Field>
              <Field label="MAC">
                <input
                  class={inputClass}
                  value={config.ethernet_settings.mac}
                  onInput={(e) =>
                    updateSectionField(
                      "mini_base",
                      "ethernet_settings",
                      "mac",
                      e.currentTarget.value,
                    )
                  }
                />
              </Field>
              <Field label="Link Speed">
                <select
                  class={selectClass}
                  value={config.ethernet_settings.link_speed}
                  onChange={(e) =>
                    updateSectionField(
                      "mini_base",
                      "ethernet_settings",
                      "link_speed",
                      e.currentTarget.value,
                    )
                  }
                >
                  <option>Auto</option>
                  <option>100 Mbps</option>
                  <option>10 Mbps</option>
                </select>
              </Field>
            </div>
          </SectionCard>

          <SectionCard title="Digital I/O Settings">
            <Field label="ID">
              <input
                class={inputClass}
                value={config.digital_io_settings.id}
                onInput={(e) =>
                  updateSectionField(
                    "mini_base",
                    "digital_io_settings",
                    "id",
                    e.currentTarget.value,
                  )
                }
              />
            </Field>
            <div class="mt-4 space-y-3">
              {config.digital_io_settings.inputs.map((input, index) => (
                <div
                  key={input.name}
                  class="flex items-center justify-between border-b border-dashed border-gray-200 pb-2 text-sm"
                >
                  <span class="font-medium text-gray-700">{input.name}</span>
                  <select
                    class="rounded-lg border border-gray-300 px-3 py-1.5 text-sm text-gray-700"
                    value={input.state}
                    onChange={(e) =>
                      updateDigitalInputState(
                        index,
                        e.currentTarget.value as "HIGH" | "LOW",
                      )
                    }
                  >
                    <option value="HIGH">HIGH</option>
                    <option value="LOW">LOW</option>
                  </select>
                </div>
              ))}
              {config.digital_io_settings.outputs.map((output, index) => (
                <div
                  key={output.name}
                  class="flex items-center justify-between border-b border-dashed border-gray-200 pb-2 text-sm last:border-b-0"
                >
                  <span class="font-medium text-gray-700">{output.name}</span>
                  <label class="inline-flex items-center gap-2">
                    <input
                      type="checkbox"
                      checked={output.enabled}
                      onChange={(e) =>
                        updateDigitalOutput(index, e.currentTarget.checked)
                      }
                    />
                    <span class="text-gray-600">
                      {output.enabled ? "On" : "Off"}
                    </span>
                  </label>
                </div>
              ))}
            </div>
          </SectionCard>

          <SectionCard
            title="SD Card Manager"
            badge={config.sd_card_manager.tag}
          >
            <Field label="ID">
              <input
                class={inputClass}
                value={config.sd_card_manager.id}
                onInput={(e) =>
                  updateSectionField(
                    "mini_base",
                    "sd_card_manager",
                    "id",
                    e.currentTarget.value,
                  )
                }
              />
            </Field>
            <div class="mt-4">
              <KeyValue
                label="Capacity"
                value={`${config.sd_card_manager.capacity_used_gb} / ${config.sd_card_manager.capacity_total_gb} GB`}
              />
              <div class="mt-2 h-2 overflow-hidden rounded-full bg-gray-200">
                <div
                  class="h-full bg-primary"
                  style={`width:${(config.sd_card_manager.capacity_used_gb / config.sd_card_manager.capacity_total_gb) * 100}%`}
                />
              </div>
              <div class="mt-2 space-y-1">
                <KeyValue
                  label="Filesystem"
                  value={config.sd_card_manager.filesystem}
                />
                <KeyValue
                  label="Data Logging"
                  value={config.sd_card_manager.data_logging}
                />
                <KeyValue
                  label="Bridge"
                  value={config.sd_card_manager.web_server_sd_bridge_status}
                />
              </div>
            </div>
          </SectionCard>

          <SectionCard title="SHT41 Sensor">
            <div class="mb-4 flex items-center justify-between">
              <Field label="ID">
                <input
                  class={inputClass}
                  value={config.sht41_sensor.id}
                  onInput={(e) =>
                    updateSectionField(
                      "mini_base",
                      "sht41_sensor",
                      "id",
                      e.currentTarget.value,
                    )
                  }
                />
              </Field>
              <label class="ml-4 mt-6 inline-flex items-center gap-2 text-sm text-gray-700">
                <input
                  type="checkbox"
                  checked={config.sht41_sensor.enabled}
                  onChange={(e) =>
                    updateSectionField(
                      "mini_base",
                      "sht41_sensor",
                      "enabled",
                      e.currentTarget.checked,
                    )
                  }
                />
                Enabled
              </label>
            </div>
            <div class="grid grid-cols-2 gap-4">
              <div class="rounded-xl bg-gray-50 p-4">
                <div class="text-3xl font-bold text-gray-900">
                  {config.sht41_sensor.temperature_c}
                </div>
                <div class="text-sm text-gray-500">Temperature (deg C)</div>
              </div>
              <div class="rounded-xl bg-gray-50 p-4">
                <div class="text-3xl font-bold text-gray-900">
                  {config.sht41_sensor.humidity_percent}
                </div>
                <div class="text-sm text-gray-500">Humidity (%RH)</div>
              </div>
            </div>
            <div class="mt-4 grid grid-cols-1 gap-4 md:grid-cols-2">
              <Field label="Sampling Interval">
                <select
                  class={selectClass}
                  value={config.sht41_sensor.sampling_interval}
                  onChange={(e) =>
                    updateSectionField(
                      "mini_base",
                      "sht41_sensor",
                      "sampling_interval",
                      e.currentTarget.value,
                    )
                  }
                >
                  <option>1 s</option>
                  <option>5 s</option>
                  <option>10 s</option>
                  <option>60 s</option>
                </select>
              </Field>
              <Field label="Status">
                <input
                  class={inputClass}
                  value={config.sht41_sensor.status_text}
                  onInput={(e) =>
                    updateSectionField(
                      "mini_base",
                      "sht41_sensor",
                      "status_text",
                      e.currentTarget.value,
                    )
                  }
                />
              </Field>
            </div>
          </SectionCard>
        </LayoutGrid>
      </div>
    </div>
  </section>
);
