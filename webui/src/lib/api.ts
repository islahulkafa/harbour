const TOKEN_KEY = 'harbour_api_token';

export type TorrentStateName =
  | 'downloading'
  | 'seeding'
  | 'paused'
  | 'checking'
  | 'queued'
  | 'error'
  | string;

export interface GlobalStats {
  session_downloaded_bytes: number;
  session_uploaded_bytes: number;
}

export interface SessionStatus {
  listen_port: number;
  dht_nodes: number;
  torrent_count: number;
  total_download_bps: number;
  total_upload_bps: number;
  global_stats?: GlobalStats;
  alt_speed_active: boolean;
}

export interface TorrentSummary {
  id: number;
  name: string;
  info_hash: string;
  state: TorrentStateName;
  progress: number;
  total_bytes: number;
  wanted_bytes?: number;
  downloaded_bytes: number;
  uploaded_bytes: number;
  download_bps: number;
  upload_bps: number;
  eta_seconds: number;
  peers?: number;
  seeds?: number;
}

export interface TorrentFile {
  path: string;
  length: number;
  completed_bytes: number;
}

export interface TorrentPeer {
  address: string;
  client?: string;
  download_bps: number;
  upload_bps: number;
  progress: number;
}

export interface TorrentTracker {
  url: string;
  status: string;
  seeders: number;
  leechers: number;
}

export interface TorrentDetail extends Omit<TorrentSummary, 'peers'> {
  version: string;
  piece_count: number;
  verified_bytes: number;
  wanted_bytes: number;
  save_path?: string;
  category?: string;
  have_pieces?: boolean[];
  files?: TorrentFile[];
  peers?: TorrentPeer[];
  trackers?: TorrentTracker[];
}

export interface TorrentsResponse {
  torrents: TorrentSummary[];
}

export interface AddTorrentPayload {
  magnet?: string;
  torrent_base64?: string;
  save_path?: string;
  category?: string;
  paused: boolean;
}

export interface SpeedSample {
  dl: number;
  ul: number;
}

export class ApiError extends Error {
  status: number;

  constructor(message: string, status: number) {
    super(message);
    this.name = 'ApiError';
    this.status = status;
  }
}

export function getStoredToken(): string {
  return sessionStorage.getItem(TOKEN_KEY) || '';
}

export function setStoredToken(token: string): void {
  if (token) {
    sessionStorage.setItem(TOKEN_KEY, token);
  } else {
    sessionStorage.removeItem(TOKEN_KEY);
  }
}

export async function apiFetch<T>(path: string, options: RequestInit = {}): Promise<T> {
  const token = getStoredToken();
  const headers = new Headers(options.headers || {});
  if (token) {
    headers.set('Authorization', `Bearer ${token}`);
  }
  if (options.body && !headers.has('Content-Type')) {
    headers.set('Content-Type', 'application/json');
  }
  const resp = await fetch(path, { ...options, headers });
  if (resp.status === 401) {
    throw new ApiError('Unauthorized', 401);
  }
  const data = (await resp.json().catch(() => ({}))) as { error?: string } & T;
  if (!resp.ok) {
    throw new ApiError(data.error || `Request failed (${resp.status})`, resp.status);
  }
  return data;
}

export function formatBytes(bytes: number | undefined): string {
  const n = Number(bytes) || 0;
  if (n < 1024) return `${n} B`;
  if (n < 1024 ** 2) return `${(n / 1024).toFixed(1)} KiB`;
  if (n < 1024 ** 3) return `${(n / 1024 ** 2).toFixed(1)} MiB`;
  if (n < 1024 ** 4) return `${(n / 1024 ** 3).toFixed(2)} GiB`;
  return `${(n / 1024 ** 4).toFixed(2)} TiB`;
}

export function formatRate(bps: number | undefined): string {
  const n = Number(bps) || 0;
  if (n < 1024) return `${Math.round(n)} B/s`;
  if (n < 1024 ** 2) return `${(n / 1024).toFixed(1)} KiB/s`;
  return `${(n / 1024 ** 2).toFixed(2)} MiB/s`;
}

export function formatEta(seconds: number | undefined): string {
  const s = Number(seconds);
  if (!Number.isFinite(s) || s < 0) return '—';
  if (s < 60) return `${s}s`;
  if (s < 3600) return `${Math.floor(s / 60)}m ${s % 60}s`;
  const h = Math.floor(s / 3600);
  const m = Math.floor((s % 3600) / 60);
  return `${h}h ${m}m`;
}
