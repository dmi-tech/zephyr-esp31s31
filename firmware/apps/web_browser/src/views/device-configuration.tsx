import { useCallback, useEffect, useRef, useState } from "preact/hooks";
import { useBoardStatus } from "../utils/useBoardStatus";
import { DiagnosticNotice } from "../components/DiagnosticNotice";
import {
  type DeviceConfig,
  type DeviceConfigTopic,
  getDeviceConfig,
  updateDeviceConfig,
} from "../service/deviceConfigApi";
import { UI_RULES, cn } from "../ui/ui-rules";
import { useIsMobile } from "../utils/useMediaQuery";
import { MiniBaseSection } from "./device-configuration-mini-base";
import { MiniSystemSection } from "./device-configuration-mini-system";
import { MqttBridgeSection } from "./device-configuration-mqtt-bridge";
import {
  SectionActions,
  type UpdateSectionField,
} from "./device-configuration-shared";

interface DeviceConfigurationProps {
  sidebarExpanded?: boolean;
}

export const DeviceConfiguration = ({
  sidebarExpanded = false,
}: DeviceConfigurationProps) => {
  const access = useBoardStatus();
  const isMobile = useIsMobile();

  const [deviceConfig, setDeviceConfig] = useState<DeviceConfig | null>(null);
  const [isConfigLoading, setIsConfigLoading] = useState(true);
  const [configError, setConfigError] = useState<string | null>(null);
  const [isSavingConfig, setIsSavingConfig] = useState(false);
  const isMountedRef = useRef(true);
  const hasFetchedConfigRef = useRef(false);

  useEffect(() => {
    return () => {
      isMountedRef.current = false;
    };
  }, []);

  const reloadDeviceConfig = useCallback(async () => {
    try {
      setIsConfigLoading(true);
      const data = await getDeviceConfig();
      if (!isMountedRef.current) return;
      setDeviceConfig(data);
      setConfigError(null);
    } catch (error) {
      console.error("Failed to fetch device config:", error);
      if (!isMountedRef.current) return;
      setConfigError(
        "Device configuration is unavailable. No bundled example is shown as live data.",
      );
      setDeviceConfig(null);
    } finally {
      if (!isMountedRef.current) return;
      setIsConfigLoading(false);
    }
  }, []);

  useEffect(() => {
    if (hasFetchedConfigRef.current) return;
    hasFetchedConfigRef.current = true;
    reloadDeviceConfig();
    return () => {
      hasFetchedConfigRef.current = false;
    };
  }, [reloadDeviceConfig]);

  const updateSectionField = useCallback<UpdateSectionField>(
    (group, section, field, value) => {
      setDeviceConfig((prev) => {
        if (!prev) return prev;
        return {
          ...prev,
          [group]: {
            ...(prev[group] as Record<string, unknown>),
            [section]: {
              ...((prev[group] as Record<string, unknown>)[section] as Record<
                string,
                unknown
              >),
              [field]: value,
            },
          },
        } as DeviceConfig;
      });
    },
    [],
  );

  const updateDigitalInputState = useCallback(
    (index: number, state: "HIGH" | "LOW") => {
      setDeviceConfig((prev) => {
        if (!prev) return prev;
        const inputs = [...prev.mini_base.digital_io_settings.inputs];
        inputs[index] = { ...inputs[index], state };
        return {
          ...prev,
          mini_base: {
            ...prev.mini_base,
            digital_io_settings: {
              ...prev.mini_base.digital_io_settings,
              inputs,
            },
          },
        };
      });
    },
    [],
  );

  const updateDigitalOutput = useCallback((index: number, enabled: boolean) => {
    setDeviceConfig((prev) => {
      if (!prev) return prev;
      const outputs = [...prev.mini_base.digital_io_settings.outputs];
      outputs[index] = { ...outputs[index], enabled };
      return {
        ...prev,
        mini_base: {
          ...prev.mini_base,
          digital_io_settings: {
            ...prev.mini_base.digital_io_settings,
            outputs,
          },
        },
      };
    });
  }, []);

  const updateTopic = useCallback(
    (index: number, field: keyof DeviceConfigTopic, value: string | number) => {
      setDeviceConfig((prev) => {
        if (!prev) return prev;
        const topics = [...prev.mqtt_bridge.base_topics.topics];
        topics[index] = {
          ...topics[index],
          [field]: value,
        } as DeviceConfigTopic;
        return {
          ...prev,
          mqtt_bridge: {
            ...prev.mqtt_bridge,
            base_topics: {
              ...prev.mqtt_bridge.base_topics,
              topics,
            },
          },
        };
      });
    },
    [],
  );

  const addTopic = useCallback(() => {
    setDeviceConfig((prev) => {
      if (!prev) return prev;
      return {
        ...prev,
        mqtt_bridge: {
          ...prev.mqtt_bridge,
          base_topics: {
            ...prev.mqtt_bridge.base_topics,
            topics: [
              ...prev.mqtt_bridge.base_topics.topics,
              { topic: "site/gw01/new-topic", direction: "PUB", qos: 1 },
            ],
          },
        },
      };
    });
  }, []);

  const deleteTopic = useCallback((index: number) => {
    setDeviceConfig((prev) => {
      if (!prev) return prev;
      return {
        ...prev,
        mqtt_bridge: {
          ...prev.mqtt_bridge,
          base_topics: {
            ...prev.mqtt_bridge.base_topics,
            topics: prev.mqtt_bridge.base_topics.topics.filter(
              (_, i) => i !== index,
            ),
          },
        },
      };
    });
  }, []);

  const resetDeviceConfig = useCallback(() => {
    reloadDeviceConfig();
  }, [reloadDeviceConfig]);

  const saveDeviceConfig = useCallback(async () => {
    if (!deviceConfig) return;
    try {
      setIsSavingConfig(true);
      const saved = await updateDeviceConfig(deviceConfig);
      if (!isMountedRef.current) return;
      setDeviceConfig(saved);
      setConfigError(null);
    } catch (error) {
      console.error(error);
      if (!isMountedRef.current) return;
      setConfigError("Unable to save configuration");
    } finally {
      if (!isMountedRef.current) return;
      setIsSavingConfig(false);
    }
  }, [deviceConfig]);

  const effectiveConfig = deviceConfig;

  if (access.loading || access.error || access.readOnly || !effectiveConfig) {
    return <DiagnosticNotice title="Device Configuration" sidebarExpanded={sidebarExpanded}
      message={access.loading ? "Checking device capabilities..." : access.error ||
        (access.readOnly ? "Read-only dashboard: hardware configuration is not exposed for editing by this firmware." :
          configError || "Loading device configuration...")}>
      <button type="button" disabled class={UI_RULES.button.disabled}>Apply Configuration</button>
    </DiagnosticNotice>;
  }

  return (
    <div class="flex h-full w-full flex-col">
      <div
        class={`${UI_RULES.header.base} h-20 flex items-center ${sidebarExpanded ? UI_RULES.header.paddingExpanded : UI_RULES.header.paddingCollapsed}`}
      >
        <h1 class="w-full px-4 text-center text-xl font-semibold text-gray-900 md:px-6 md:!text-left">
          Device Configuration
        </h1>
      </div>

      <div
        class={cn(
          "flex w-full flex-1 self-stretch flex-col overflow-y-auto px-4 py-4 md:px-6 md:py-6",
          UI_RULES.colors.bgGrayLight,
        )}
      >
        {configError ? (
          <div class="mb-4 rounded-md bg-amber-50 py-2 text-sm text-amber-700">
            {configError}
          </div>
        ) : null}

        <div
          class={cn(
            "mb-6 flex gap-4",
            isMobile
              ? "flex-col items-start"
              : "items-start justify-between",
          )}
        >
          <div class="text-sm text-gray-600">
            Configure the two hardware modules of the device - the{" "}
            <strong>Mini Base Board</strong> and the{" "}
            <strong>Mini System on Module</strong> - plus the{" "}
            <strong>MQTT Bridge</strong>.
          </div>

          <div class={cn("flex shrink-0 gap-3", isMobile ? "w-full" : "")}>
            <button
              class="rounded-xl bg-gray-100 px-4 py-2.5 text-sm font-semibold text-gray-700 hover:bg-gray-200"
              onClick={resetDeviceConfig}
            >
              Reset
            </button>
            <button
              class="rounded-xl bg-primary px-4 py-2.5 text-sm font-semibold text-white hover:bg-primary-hover disabled:opacity-60"
              onClick={saveDeviceConfig}
              disabled={isSavingConfig || isConfigLoading}
            >
              {isSavingConfig ? "Saving..." : "Apply Configuration"}
            </button>
          </div>
        </div>

        <div class="space-y-6">
          <MiniBaseSection
            config={effectiveConfig.mini_base}
            updateSectionField={updateSectionField}
            updateDigitalInputState={updateDigitalInputState}
            updateDigitalOutput={updateDigitalOutput}
          />
          <MiniSystemSection
            config={effectiveConfig.mini_system}
            updateSectionField={updateSectionField}
          />
          <MqttBridgeSection
            config={effectiveConfig.mqtt_bridge}
            updateSectionField={updateSectionField}
            updateTopic={updateTopic}
            addTopic={addTopic}
            deleteTopic={deleteTopic}
          />
        </div>
      </div>

    </div>
  );
};

export default DeviceConfiguration;
