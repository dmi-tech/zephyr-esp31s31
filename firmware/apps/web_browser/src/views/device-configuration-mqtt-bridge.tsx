import type {
  DeviceConfig,
  DeviceConfigTopic,
} from "../service/deviceConfigApi";
import {
  BoardHeader,
  Field,
  LayoutGrid,
  SectionCard,
  inputClass,
  selectClass,
  type UpdateSectionField,
} from "./device-configuration-shared";

export const MqttBridgeSection = ({
  config,
  updateSectionField,
  updateTopic,
  addTopic,
  deleteTopic,
}: {
  config: DeviceConfig["mqtt_bridge"];
  updateSectionField: UpdateSectionField;
  updateTopic: (
    index: number,
    field: keyof DeviceConfigTopic,
    value: string | number,
  ) => void;
  addTopic: () => void;
  deleteTopic: (index: number) => void;
}) => (
  <section class="rounded-2xl p-5 md:p-0 flex flex-col gap-4">
    <div class="rounded-2xl border border-gray-200 bg-white p-4 md:p-5">
      <BoardHeader
        icon="📡"
        title="MQTT Bridge"
        subtitle="Cloud uplink - broker connection and base topics"
        status={config.status}
      />

      <div class="mt-4">
        <LayoutGrid>
          <SectionCard title="Connection" badge={config.connection.tag}>
            <div class="grid grid-cols-1 gap-4 md:grid-cols-2">
              <Field label="ID">
                <input
                  class={inputClass}
                  value={config.connection.id}
                  onInput={(e) =>
                    updateSectionField(
                      "mqtt_bridge",
                      "connection",
                      "id",
                      e.currentTarget.value,
                    )
                  }
                />
              </Field>
              <Field label="Broker Host">
                <input
                  class={inputClass}
                  value={config.connection.broker_host}
                  onInput={(e) =>
                    updateSectionField(
                      "mqtt_bridge",
                      "connection",
                      "broker_host",
                      e.currentTarget.value,
                    )
                  }
                />
              </Field>
              <Field label="Port">
                <input
                  class={inputClass}
                  type="number"
                  value={config.connection.port}
                  onInput={(e) =>
                    updateSectionField(
                      "mqtt_bridge",
                      "connection",
                      "port",
                      Number(e.currentTarget.value),
                    )
                  }
                />
              </Field>
              <Field label="Client ID">
                <input
                  class={inputClass}
                  value={config.connection.client_id}
                  onInput={(e) =>
                    updateSectionField(
                      "mqtt_bridge",
                      "connection",
                      "client_id",
                      e.currentTarget.value,
                    )
                  }
                />
              </Field>
              <Field label="Username">
                <input
                  class={inputClass}
                  value={config.connection.username}
                  onInput={(e) =>
                    updateSectionField(
                      "mqtt_bridge",
                      "connection",
                      "username",
                      e.currentTarget.value,
                    )
                  }
                />
              </Field>
              <Field label="QoS">
                <select
                  class={selectClass}
                  value={config.connection.qos}
                  onChange={(e) =>
                    updateSectionField(
                      "mqtt_bridge",
                      "connection",
                      "qos",
                      e.currentTarget.value,
                    )
                  }
                >
                  <option>0</option>
                  <option>1</option>
                  <option>2</option>
                </select>
              </Field>
              <Field label="Keepalive (s)">
                <input
                  class={inputClass}
                  type="number"
                  value={config.connection.keepalive_seconds}
                  onInput={(e) =>
                    updateSectionField(
                      "mqtt_bridge",
                      "connection",
                      "keepalive_seconds",
                      Number(e.currentTarget.value),
                    )
                  }
                />
              </Field>
              <Field label="TLS / SSL">
                <select
                  class={selectClass}
                  value={config.connection.tls_ssl ? "true" : "false"}
                  onChange={(e) =>
                    updateSectionField(
                      "mqtt_bridge",
                      "connection",
                      "tls_ssl",
                      e.currentTarget.value === "true",
                    )
                  }
                >
                  <option value="true">Enabled</option>
                  <option value="false">Disabled</option>
                </select>
              </Field>
              <Field label="Auto-reconnect">
                <select
                  class={selectClass}
                  value={config.connection.auto_reconnect ? "true" : "false"}
                  onChange={(e) =>
                    updateSectionField(
                      "mqtt_bridge",
                      "connection",
                      "auto_reconnect",
                      e.currentTarget.value === "true",
                    )
                  }
                >
                  <option value="true">On</option>
                  <option value="false">Off</option>
                </select>
              </Field>
            </div>
          </SectionCard>

          <SectionCard title="Base Topics">
            <div class="mb-4">
              <Field label="ID">
                <input
                  class={inputClass}
                  value={config.base_topics.id}
                  onInput={(e) =>
                    updateSectionField(
                      "mqtt_bridge",
                      "base_topics",
                      "id",
                      e.currentTarget.value,
                    )
                  }
                />
              </Field>
            </div>
            <div class="space-y-3">
              {config.base_topics.topics.map((topic, index) => (
                <div
                  key={`${topic.topic}-${index}`}
                  class="rounded-xl border border-gray-200 bg-gray-50 p-3"
                >
                  <div class="grid grid-cols-1 gap-3 md:grid-cols-[1fr_auto_auto_auto]">
                    <input
                      class={inputClass}
                      value={topic.topic}
                      onInput={(e) =>
                        updateTopic(index, "topic", e.currentTarget.value)
                      }
                    />
                    <select
                      class={selectClass}
                      value={topic.direction}
                      onChange={(e) =>
                        updateTopic(index, "direction", e.currentTarget.value)
                      }
                    >
                      <option value="PUB">PUB</option>
                      <option value="SUB">SUB</option>
                    </select>
                    <select
                      class={selectClass}
                      value={String(topic.qos)}
                      onChange={(e) =>
                        updateTopic(index, "qos", Number(e.currentTarget.value))
                      }
                    >
                      <option value="0">QoS 0</option>
                      <option value="1">QoS 1</option>
                      <option value="2">QoS 2</option>
                    </select>
                    <button
                      class="rounded-lg bg-red-50 px-3 py-2 text-sm font-semibold text-red-600 hover:bg-red-100"
                      onClick={() => deleteTopic(index)}
                    >
                      Delete
                    </button>
                  </div>
                </div>
              ))}
            </div>
            <div class="mt-4 flex justify-end">
              <button
                class="rounded-xl bg-gray-100 px-4 py-2.5 text-sm font-semibold text-gray-700 hover:bg-gray-200"
                onClick={addTopic}
              >
                + Add Topic
              </button>
            </div>
          </SectionCard>
        </LayoutGrid>
      </div>
    </div>
  </section>
);
