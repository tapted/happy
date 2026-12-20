export interface DeviceInfo {
  identifiers?: string[] | string;
  name?: string;
  manufacturer?: string;
  model?: string;
  sw_version?: string;
}

export interface DiscoveryPayload {
  name?: string;
  unique_id?: string;
  state_topic?: string;
  command_topic?: string;
  device_class?: string;
  unit_of_measurement?: string;
  icon?: string;
  entity_category?: 'diagnostic' | 'config' | string;
  schema?: string;
  optimistic?: boolean;
  brightness?: boolean;
  color_mode?: boolean;
  supported_color_modes?: string[];
  effect?: boolean;
  effect_list?: string[];
  options?: string[];
  device?: DeviceInfo;
  [key: string]: unknown;
}

export interface SnapshotEntityDto {
  discovery_topic: string;
  discovery: DiscoveryPayload;
  state_topic: string;
  state: string;
}

export interface SnapshotResponse {
  logs_url?: string;
  entities: SnapshotEntityDto[];
}

export interface SamplePoint {
  t: number; // Epoch ms
  v: number;
}

export type SectionKind = 'controls' | 'sensors' | 'diagnostics';

export interface EntityModel {
  id: string; // unique_id fallback to state_topic
  domain: string;
  discoveryTopic: string;
  stateTopic: string;
  commandTopic?: string;
  discovery: DiscoveryPayload;
  rawState: string;
  lastUpdated: number;
  section: SectionKind;
  isNumeric: boolean;
  history: SamplePoint[];
}

export type ConnectionStatus = 'connecting' | 'connected' | 'reconnecting' | 'offline';

export interface LightStatePayload {
  state?: 'ON' | 'OFF' | string;
  brightness?: number;
  color_mode?: string;
  color?: { r: number; g: number; b: number };
  effect?: string;
}

// Minimal Chart.js global declaration (loaded via CDN UMD)
export interface ChartInstance {
  data: {
    labels?: unknown[];
    datasets: Array<{
      label?: string;
      data: Array<number | { x: number; y: number }>;
      borderColor?: string;
      backgroundColor?: string;
      borderWidth?: number;
      fill?: boolean;
      tension?: number;
      pointRadius?: number;
      pointHoverRadius?: number;
    }>;
  };
  options: Record<string, unknown>;
  update(mode?: string): void;
  destroy(): void;
}

export interface ChartConstructor {
  new (ctx: HTMLCanvasElement, config: Record<string, unknown>): ChartInstance;
}

declare global {
  interface Window {
    Chart?: ChartConstructor;
  }
}
