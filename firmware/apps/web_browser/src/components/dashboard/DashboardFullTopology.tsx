import { Fragment } from "preact";
import type { DashboardTopologyViewData } from "../../service/dashboardTopologyApi";

interface DashboardFullTopologyProps {
  topology: DashboardTopologyViewData;
}

const LINE_COLOR = "#111";

const isOn = (status?: boolean) => status === true;

const getChannel = (
  channels: DashboardTopologyViewData["left_channels"],
  id: string,
): DashboardTopologyViewData["left_channels"][number] | undefined =>
  channels.find((channel) => channel.id === id);

const getTransport = (
  transports: DashboardTopologyViewData["transports"],
  type: string,
): DashboardTopologyViewData["transports"][number] | undefined =>
  transports.find(
    (transport) => transport.type.toLowerCase() === type.toLowerCase(),
  );

export const DashboardFullTopology = ({
  topology,
}: DashboardFullTopologyProps) => {
  const sensorBox = {
    x: 150,
    width: 207,
    height: 90,
  };
  const interfaceBox = {
    x: 420,
    width: 207,
    height: 90,
  };
  const serialDebug = {
    x: 970,
    y: 540,
    width: 300,
    height: 100,
  };
  const inputLineStartX = 665;
  const inputLineBendX = 820;
  const gatewayToTransportBendX = 1480;
  const transportToCloudBendX = 1960;
  const gateway = {
    x: 910,
    y: 230,
    width: 413,
    height: 220,
  };
  const gatewayLeftEntryPoints = [1, 2, 3].map(
    (step) => gateway.y + (gateway.height * step) / 4,
  );
  const gatewayRightEntryPoints = [1, 2, 3].map(
    (step) => gateway.y + (gateway.height * step) / 4,
  );
  const transportBoxes = {
    fourG: { x: 1680, y: 135, width: 207, height: 90 },
    wifi: { x: 1680, y: 283, width: 207, height: 90 },
    ethernet: { x: 1680, y: 440, width: 207, height: 90 },
  };
  const cloud = {
    x: 2055,
    y: 230,
    width: 329,
    height: 195,
  };
  const cloudLeftEntryPoints = [1, 2, 3].map(
    (step) => cloud.y + (cloud.height * step) / 4,
  );
  const cloudRightCenterY = cloud.y + cloud.height / 2;
  const monitor = {
    x: 2640,
    y: 258,
    width: 245,
    height: 125,
  };

  const canChannel = getChannel(topology.left_channels, "CAN");
  const rs485Channel = getChannel(topology.left_channels, "RS485");
  const ioChannel = getChannel(topology.left_channels, "IO");

  const fourGTransport = getTransport(topology.transports, "4G");
  const wifiTransport = getTransport(topology.transports, "Wifi");
  const ethernetTransport = getTransport(topology.transports, "Ethernet");

  const leftItems = [
    {
      y: 140,
      label: "CAN",
      icon: "can" as const,
      sub: canChannel?.value ?? "",
      sensor_status: canChannel?.sensor_status,
      status: canChannel?.status,
    },
    {
      y: 295,
      label: "RS485",
      icon: "rs485" as const,
      sub: rs485Channel?.value ?? "",
      sensor_status: rs485Channel?.sensor_status,
      status: rs485Channel?.status,
    },
    {
      y: 450,
      label: "I/O",
      icon: "io" as const,
      sensor_status: ioChannel?.sensor_status,
      status: ioChannel?.status,
      pathTopText: `In | ${ioChannel?.valueInput ?? "-"}`,
      pathBottomText: `Out | ${ioChannel?.valueOutput ?? "-"}`,
    },
  ];

  const BoxText = ({
    x,
    y,
    width,
    height = 49,
    label,
    icon,
    fontSize = 18,
  }: {
    x: number;
    y: number;
    width: number;
    height?: number;
    label: string;
    icon?:
      | "sensor"
      | "can"
      | "rs485"
      | "io"
      | "gateway"
      | "signal"
      | "wifi"
      | "ethernet"
      | "cloud"
      | "monitor"
      | "terminal";
    fontSize?: number;
  }) => {
    const centerX = x + width / 2;
    const centerY = y + height / 2;
    const iconSize = icon === "wifi" ? 40 : 46;
    const iconZoneWidth = width * 0.3;
    const textZoneWidth = width * 0.7;
    const iconZoneCenterX = x + iconZoneWidth / 2;
    const textZoneCenterX = x + iconZoneWidth + textZoneWidth / 2;
    const iconOffsets = {
      sensor: { x: 0, y: 5 },
      can: { x: 0, y: 0 },
      rs485: { x: 0, y: 0 },
      io: { x: 0, y: 0 },
      gateway: { x: 0, y: -0.5 },
      signal: { x: 0, y: 0.5 },
      wifi: { x: 0, y: 0.5 },
      ethernet: { x: 0, y: 0.5 },
      cloud: { x: 0, y: 0 },
      monitor: { x: 0, y: 0 },
      terminal: { x: 0, y: 0.5 },
    } as const;
    const iconOffset = icon ? iconOffsets[icon] : { x: 0, y: 0 };
    const iconX = iconZoneCenterX - iconSize / 2 + iconOffset.x;
    const iconY = centerY - iconSize / 2 + iconOffset.y;
    const textX = icon ? textZoneCenterX : centerX;

    const iconProps = {
      fill: "none",
      stroke: "#fff",
      strokeWidth: 2.4,
      strokeLinecap: "round" as const,
      strokeLinejoin: "round" as const,
    };

    return (
      <g>
        {icon && (
          <g
            transform={`translate(${iconX}, ${iconY}) scale(${iconSize / 20})`}
          >
            {icon === "sensor" && (
              <>
                <circle cx="10" cy="10" r="2" fill="#fff" />
                <path d="M5.5 10 A4.5 4.5 0 0 1 14.5 10" {...iconProps} />
                <path d="M3 10 A7 7 0 0 1 17 10" {...iconProps} />
              </>
            )}

            {icon === "can" && (
              <>
                <path d="M3 10 H17" {...iconProps} />
                <circle cx="5" cy="10" r="2" fill="#fff" />
                <circle cx="10" cy="10" r="2" fill="#fff" />
                <circle cx="15" cy="10" r="2" fill="#fff" />
              </>
            )}

            {icon === "rs485" && (
              <path d="M5 6 H15 M5 10 H15 M5 14 H15" {...iconProps} />
            )}

            {icon === "io" && (
              <path
                d="M4 6 H16 M16 6 L12 2 M16 6 L12 10 M16 14 H4 M4 14 L8 10 M4 14 L8 18"
                {...iconProps}
              />
            )}

            {icon === "gateway" && (
              <>
                <rect x="3" y="6" width="14" height="9" rx="2" {...iconProps} />
                <path d="M6 10 H14" {...iconProps} />
                <path d="M12 8 L14 10 L12 12" {...iconProps} />
                <path d="M8 8 L6 10 L8 12" {...iconProps} />
              </>
            )}

            {icon === "signal" && (
              <path d="M5 16 V12 M10 16 V8 M15 16 V4" {...iconProps} />
            )}

            {icon === "wifi" && (
              <>
                <path d="M3 7 C7 4 13 4 17 7" {...iconProps} />
                <path d="M6 11 C8.5 9 11.5 9 14 11" {...iconProps} />
                <circle cx="10" cy="15" r="1.8" fill="#fff" />
              </>
            )}

            {icon === "ethernet" && (
              <>
                <path d="M6 4 H14 V7 H16 V16 H4 V7 H6 Z" {...iconProps} />
                <path d="M8 10 V12 M10 10 V13 M12 10 V12" {...iconProps} />
              </>
            )}

            {icon === "cloud" && (
              <path
                d="M6 15 H15 C18 15 19 12 17 10 C17 6 13 5 11 7 C9 4 4 6 5 10 C2 10 2 15 6 15 Z"
                {...iconProps}
              />
            )}

            {icon === "monitor" && (
              <>
                <rect
                  x="3"
                  y="4"
                  width="14"
                  height="10"
                  rx="2"
                  {...iconProps}
                />
                <path d="M10 14 V18 M7 18 H13" {...iconProps} />
              </>
            )}

            {icon === "terminal" && (
              <>
                <path d="M4 6 L8 10 L4 14" {...iconProps} />
                <path d="M10 14 H16" {...iconProps} />
                <path d="M10 6 H12" {...iconProps} />
              </>
            )}
          </g>
        )}

        <text
          x={textX}
          y={centerY}
          dominantBaseline="middle"
          textAnchor="middle"
          fontSize={fontSize}
          fontWeight="700"
          fill="#fff"
        >
          {label}
        </text>
      </g>
    );
  };

  const BoxFrame = ({
    x,
    y,
    width,
    height,
    kind = "secondary",
    status = false,
  }: {
    x: number;
    y: number;
    width: number;
    height: number;
    kind?: "primary" | "secondary" | "debug";
    status?: boolean;
  }) => {
    const rx = kind === "primary" ? 18 : 14;
    const bodyFill =
      kind === "primary"
        ? "url(#box-fill-primary)"
        : kind === "debug"
          ? "url(#box-fill-debug)"
          : "url(#box-fill-secondary)";
    const stroke = kind === "primary" ? "#3a404a" : "#2a2f37";
    const statusDotFill = isOn(status) ? "#10b981" : "#6b7280";
    const statusDotStroke = isOn(status) ? "#d1fae5" : "#d1d5db";

    return (
      <g filter="url(#box-shadow)">
        <rect
          x={x}
          y={y}
          width={width}
          height={height}
          rx={rx}
          fill={bodyFill}
          stroke={stroke}
          strokeWidth="2.2"
        />
        <rect
          x={x + 1.5}
          y={y + 1.5}
          width={width - 3}
          height={Math.max(14, height * 0.22)}
          rx={Math.max(10, rx - 3)}
          fill="url(#box-highlight)"
          opacity="0.75"
        />
        <circle
          cx={x + width - 16}
          cy={y + 16}
          r="6.5"
          fill={statusDotFill}
          stroke={statusDotStroke}
          strokeWidth="1.4"
        />
      </g>
    );
  };

  return (
    <section class="rounded-xl border border-gray-200 bg-white p-4 md:p-5">
      <h2 class="text-[1.6rem] font-semibold leading-none text-gray-900">
        Full Connection Diagram
      </h2>

      <div class="mt-4 overflow-hidden rounded-xl border border-gray-200 bg-gray-50 p-4">
        <svg
          viewBox="0 0 3100 820"
          xmlns="http://www.w3.org/2000/svg"
          class="w-full"
          style={{
            width: "100%",
            height: "auto",
            display: "block",
            fontFamily: "inherit",
            shapeRendering: "geometricPrecision",
          }}
          preserveAspectRatio="xMidYMid meet"
        >
          <defs>
            <linearGradient id="box-fill-secondary" x1="0" y1="0" x2="0" y2="1">
              <stop offset="0%" stopColor="#15181d" />
              <stop offset="100%" stopColor="#090a0c" />
            </linearGradient>
            <linearGradient id="box-fill-primary" x1="0" y1="0" x2="0" y2="1">
              <stop offset="0%" stopColor="#121417" />
              <stop offset="100%" stopColor="#050607" />
            </linearGradient>
            <linearGradient id="box-fill-debug" x1="0" y1="0" x2="0" y2="1">
              <stop offset="0%" stopColor="#16181c" />
              <stop offset="100%" stopColor="#0c0d10" />
            </linearGradient>
            <linearGradient id="box-highlight" x1="0" y1="0" x2="0" y2="1">
              <stop offset="0%" stopColor="#ffffff" stopOpacity="0.2" />
              <stop offset="100%" stopColor="#ffffff" stopOpacity="0" />
            </linearGradient>
            <filter
              id="box-shadow"
              x="-20%"
              y="-20%"
              width="140%"
              height="160%"
            >
              <feDropShadow
                dx="0"
                dy="7"
                stdDeviation="8"
                floodColor="#020304"
                floodOpacity="0.18"
              />
            </filter>
            <marker
              id="arrow-black"
              markerWidth="5.5"
              markerHeight="5.5"
              refX="4.8"
              refY="2.75"
              orient="auto"
              markerUnits="strokeWidth"
            >
              <path d="M0,0 L5.5,2.75 L0,5.5 Z" fill={LINE_COLOR} />
            </marker>
          </defs>

          {leftItems.map((item, index) => {
            const sensorY = item.y;
            const boxY = item.y;
            const lineY = item.y + sensorBox.height / 2;
            const plusX =
              sensorBox.x +
              sensorBox.width +
              (interfaceBox.x - (sensorBox.x + sensorBox.width)) / 2;
            const pathSubLabelX = inputLineStartX + 45;
            const ioPathLabelX = (inputLineStartX + inputLineBendX) / 2;

            return (
              <g key={item.label}>
                <BoxFrame
                  x={sensorBox.x}
                  y={sensorY}
                  width={sensorBox.width}
                  height={sensorBox.height}
                  status={item.sensor_status}
                />
                <BoxText
                  x={sensorBox.x}
                  y={sensorY}
                  width={sensorBox.width}
                  height={sensorBox.height}
                  label="Sensor"
                  icon="sensor"
                  fontSize={31}
                />

                <text
                  x={plusX}
                  y={sensorY + 60}
                  textAnchor="middle"
                  fontSize="48"
                  fontWeight="700"
                  fill="#111"
                >
                  +
                </text>

                <BoxFrame
                  x={interfaceBox.x}
                  y={boxY}
                  width={interfaceBox.width}
                  height={interfaceBox.height}
                  status={item.status}
                />
                <BoxText
                  x={interfaceBox.x}
                  y={boxY}
                  width={interfaceBox.width}
                  height={interfaceBox.height}
                  label={item.label}
                  icon={item.icon}
                  fontSize={31}
                />

                {item.sub ? (
                  <text
                    x={pathSubLabelX}
                    y={item.y + 25}
                    fontSize="23"
                    fill="#111"
                  >
                    {item.sub}
                  </text>
                ) : null}

                <circle
                  cx={inputLineStartX}
                  cy={lineY}
                  r="7"
                  fill={LINE_COLOR}
                />
                <path
                  d={`M${inputLineStartX} ${lineY} H${inputLineBendX} V${gatewayLeftEntryPoints[index]} H${gateway.x}`}
                  fill="none"
                  stroke={LINE_COLOR}
                  strokeWidth="5"
                  markerEnd="url(#arrow-black)"
                />

                {item.pathTopText ? (
                  <text
                    x={ioPathLabelX}
                    y={lineY - 14}
                    textAnchor="middle"
                    fontSize="22"
                    fill="#111"
                  >
                    {item.pathTopText}
                  </text>
                ) : null}

                {item.pathBottomText ? (
                  <text
                    x={ioPathLabelX}
                    y={lineY + 32}
                    textAnchor="middle"
                    fontSize="22"
                    fill="#111"
                  >
                    {item.pathBottomText}
                  </text>
                ) : null}
              </g>
            );
          })}

          <BoxFrame
            x={gateway.x}
            y={gateway.y}
            width={gateway.width}
            height={gateway.height}
            kind="primary"
            status={topology.gateway.status}
          />
          <BoxText
            x={gateway.x}
            y={gateway.y}
            width={gateway.width}
            height={gateway.height}
            label="Gateway"
            icon="gateway"
            fontSize={40}
          />

          <path
            d={`M${serialDebug.x + serialDebug.width / 2} ${serialDebug.y} V${gateway.y + gateway.height}`}
            fill="none"
            stroke={LINE_COLOR}
            strokeWidth="5"
            markerEnd="url(#arrow-black)"
          />
          <BoxFrame
            x={serialDebug.x}
            y={serialDebug.y}
            width={serialDebug.width}
            height={serialDebug.height}
            kind="debug"
            status={topology.serial_debug.status}
          />
          <BoxText
            x={serialDebug.x}
            y={serialDebug.y}
            width={serialDebug.width}
            height={serialDebug.height}
            label="Serial Debug"
            icon="terminal"
            fontSize={26}
          />

          {fourGTransport?.ipAddress ? (
            <text x="1500" y="165" fontSize="23" fill="#111">
              {fourGTransport.ipAddress}
            </text>
          ) : null}
          {wifiTransport?.ipAddress ? (
            <text x="1500" y="313" fontSize="23" fill="#111">
              {wifiTransport.ipAddress}
            </text>
          ) : null}
          {ethernetTransport?.ipAddress ? (
            <text x="1500" y="470" fontSize="23" fill="#111">
              {ethernetTransport.ipAddress}
            </text>
          ) : null}

          <path
            d={`M${gateway.x + gateway.width} ${gatewayRightEntryPoints[0]} H${gatewayToTransportBendX} V${transportBoxes.fourG.y + transportBoxes.fourG.height / 2} H${transportBoxes.fourG.x}`}
            fill="none"
            stroke={LINE_COLOR}
            strokeWidth="5"
            markerEnd="url(#arrow-black)"
          />

          <path
            d={`M${gateway.x + gateway.width} ${gatewayRightEntryPoints[1]} H${transportBoxes.wifi.x}`}
            fill="none"
            stroke={LINE_COLOR}
            strokeWidth="5"
            markerEnd="url(#arrow-black)"
          />

          <path
            d={`M${gateway.x + gateway.width} ${gatewayRightEntryPoints[2]} H${gatewayToTransportBendX} V${transportBoxes.ethernet.y + transportBoxes.ethernet.height / 2} H${transportBoxes.ethernet.x}`}
            fill="none"
            stroke={LINE_COLOR}
            strokeWidth="5"
            markerEnd="url(#arrow-black)"
          />

          <BoxFrame
            x={transportBoxes.fourG.x}
            y={transportBoxes.fourG.y}
            width={transportBoxes.fourG.width}
            height={transportBoxes.fourG.height}
            status={fourGTransport?.status}
          />
          <BoxText
            x={transportBoxes.fourG.x}
            y={transportBoxes.fourG.y}
            width={transportBoxes.fourG.width}
            height={transportBoxes.fourG.height}
            label="4G"
            icon="signal"
            fontSize={31}
          />

          <BoxFrame
            x={transportBoxes.wifi.x}
            y={transportBoxes.wifi.y}
            width={transportBoxes.wifi.width}
            height={transportBoxes.wifi.height}
            status={wifiTransport?.status}
          />
          <BoxText
            x={transportBoxes.wifi.x}
            y={transportBoxes.wifi.y}
            width={transportBoxes.wifi.width}
            height={transportBoxes.wifi.height}
            label="Wifi"
            icon="wifi"
            fontSize={31}
          />

          <BoxFrame
            x={transportBoxes.ethernet.x}
            y={transportBoxes.ethernet.y}
            width={transportBoxes.ethernet.width}
            height={transportBoxes.ethernet.height}
            status={ethernetTransport?.status}
          />
          <BoxText
            x={transportBoxes.ethernet.x}
            y={transportBoxes.ethernet.y}
            width={transportBoxes.ethernet.width}
            height={transportBoxes.ethernet.height}
            label="Ethernet"
            icon="ethernet"
            fontSize={29}
          />

          <path
            d={`M${transportBoxes.fourG.x + transportBoxes.fourG.width} ${transportBoxes.fourG.y + transportBoxes.fourG.height / 2} H${transportToCloudBendX} V${cloudLeftEntryPoints[0]} H${cloud.x}`}
            fill="none"
            stroke={LINE_COLOR}
            strokeWidth="5"
            strokeDasharray="6 6"
            markerEnd="url(#arrow-black)"
          />
          <path
            d={`M${transportBoxes.wifi.x + transportBoxes.wifi.width} ${transportBoxes.wifi.y + transportBoxes.wifi.height / 2} H${transportToCloudBendX} V${cloudLeftEntryPoints[1]} H${cloud.x}`}
            fill="none"
            stroke={LINE_COLOR}
            strokeWidth="5"
            strokeDasharray="6 6"
            markerEnd="url(#arrow-black)"
          />

          <BoxFrame
            x={cloud.x}
            y={cloud.y}
            width={cloud.width}
            height={cloud.height}
            kind="primary"
            status={topology.cloud.status}
          />
          <BoxText
            x={cloud.x}
            y={cloud.y}
            width={cloud.width}
            height={cloud.height}
            label="Cloud"
            icon="cloud"
            fontSize={40}
          />

          <path
            d={`M${transportBoxes.ethernet.x + transportBoxes.ethernet.width} ${transportBoxes.ethernet.y + transportBoxes.ethernet.height / 2} H${transportToCloudBendX} V${cloudLeftEntryPoints[2]} H${cloud.x}`}
            fill="none"
            stroke={LINE_COLOR}
            strokeWidth="5"
            markerEnd="url(#arrow-black)"
          />

          <path
            d={`M${transportBoxes.ethernet.x + transportBoxes.ethernet.width} ${transportBoxes.ethernet.y + transportBoxes.ethernet.height / 2} H${monitor.x + 124} V${monitor.y + monitor.height}`}
            fill="none"
            stroke={LINE_COLOR}
            strokeWidth="5"
            markerEnd="url(#arrow-black)"
          />

          <path
            d={`M${cloud.x + cloud.width} ${cloudRightCenterY} H${monitor.x - 3}`}
            fill="none"
            stroke={LINE_COLOR}
            strokeWidth="5"
            strokeDasharray="6 6"
            markerEnd="url(#arrow-black)"
          />

          <BoxFrame
            x={monitor.x}
            y={monitor.y}
            width={monitor.width}
            height={monitor.height}
            kind="primary"
            status={topology.monitor.status}
          />
          <BoxText
            x={monitor.x}
            y={monitor.y}
            width={monitor.width}
            height={monitor.height}
            label="Monitor"
            icon="monitor"
            fontSize={37}
          />
        </svg>
      </div>
    </section>
  );
};

export default DashboardFullTopology;
