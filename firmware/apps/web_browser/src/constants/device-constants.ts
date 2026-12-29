export const VOLTAGE_LIST = ["5V", "9V", "12V", "15V", "20V"] as const;
export const MICROSTEPS_LIST = [
  "1",
  "4",
  "8",
  "16",
  "32",
  "64",
  "128",
  "256",
] as const;
export const MAX_CURRENT_LIST = [
  "10%",
  "20%",
  "30%",
  "40%",
  "50%",
  "60%",
  "70%",
  "80%",
  "90%",
  "100%",
] as const;
export const STALL_THRESHOLD_LIST = [
  "0",
  "1",
  "2",
  "3",
  "4",
  "5",
  "6",
  "7",
  "8",
  "9",
  "10",
] as const;
export const STANDSTILL_MODE_LIST = [
  "Normal",
  "Freewheeling",
  "Braking",
  "Strong-Braking",
] as const;

export const LOG_LEVELS = ["ERROR", "WARN", "INFO", "DEBUG"] as const;

export type Voltage = (typeof VOLTAGE_LIST)[number];
export type Microsteps = (typeof MICROSTEPS_LIST)[number];
export type MaxCurrent = (typeof MAX_CURRENT_LIST)[number];
export type StallThreshold = (typeof STALL_THRESHOLD_LIST)[number];
export type StandstillMode = (typeof STANDSTILL_MODE_LIST)[number];
export type LogLevel = (typeof LOG_LEVELS)[number];
