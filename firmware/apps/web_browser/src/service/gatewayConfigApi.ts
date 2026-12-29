import { apiUrl } from "./apiUrl";

export const GATEWAY_CONFIG_URL = apiUrl("/api/gateway-config");

export interface GatewayStatusPill {
  label: string;
  active: boolean;
}

export interface GatewayMatrixCell {
  active?: boolean;
  idle?: boolean;
}

export interface GatewayMatrixRow {
  source: string;
  cells: GatewayMatrixCell[];
}

export interface GatewayRoutingRule {
  id: string;
  source: string;
  filter: string;
  dir: string;
  destination: string;
  mqttTopic: string;
  state: string;
  stateTone: "success" | "idle";
}

export interface GatewayConfigData {
  status_pills: GatewayStatusPill[];
  matrix_columns: string[];
  matrix_rows: GatewayMatrixRow[];
  routing_rules: GatewayRoutingRule[];
}

const isRecord = (value: unknown): value is Record<string, unknown> =>
  typeof value === "object" && value !== null;

const isStatusPill = (value: unknown): value is GatewayStatusPill =>
  isRecord(value) &&
  typeof value.label === "string" &&
  typeof value.active === "boolean";

const isMatrixCell = (value: unknown): value is GatewayMatrixCell =>
  isRecord(value) &&
  (value.active === undefined || typeof value.active === "boolean") &&
  (value.idle === undefined || typeof value.idle === "boolean");

const isMatrixRow = (value: unknown): value is GatewayMatrixRow =>
  isRecord(value) &&
  typeof value.source === "string" &&
  Array.isArray(value.cells) &&
  value.cells.every(isMatrixCell);

const isRoutingRule = (value: unknown): value is GatewayRoutingRule =>
  isRecord(value) &&
  typeof value.id === "string" &&
  typeof value.source === "string" &&
  typeof value.filter === "string" &&
  typeof value.dir === "string" &&
  typeof value.destination === "string" &&
  typeof value.mqttTopic === "string" &&
  typeof value.state === "string" &&
  (value.stateTone === "success" || value.stateTone === "idle");

const isGatewayConfigData = (payload: unknown): payload is GatewayConfigData => {
  if (!isRecord(payload)) return false;

  return (
    Array.isArray(payload.status_pills) &&
    payload.status_pills.every(isStatusPill) &&
    Array.isArray(payload.matrix_columns) &&
    payload.matrix_columns.every((column) => typeof column === "string") &&
    Array.isArray(payload.matrix_rows) &&
    payload.matrix_rows.every(isMatrixRow) &&
    Array.isArray(payload.routing_rules) &&
    payload.routing_rules.every(isRoutingRule)
  );
};

export const getGatewayConfig = async (): Promise<GatewayConfigData> => {
  const res = await fetch(GATEWAY_CONFIG_URL);

  if (!res.ok) {
    throw new Error(`HTTP error: ${res.status} ${res.statusText}`);
  }

  const text = await res.text();
  if (!text || text.trim() === "") {
    throw new Error("Empty gateway config response");
  }

  const payload = JSON.parse(text);
  if (!isGatewayConfigData(payload)) {
    throw new Error("Invalid gateway config payload");
  }

  return payload;
};
