<script lang="ts">
  import { X, Play, Pause, RefreshCw, Radio, Trash2 } from 'lucide-svelte';
  import { formatBytes, formatRate, formatEta, type TorrentDetail } from './api';

  type InspectorTab = 'general' | 'files' | 'peers' | 'trackers';

  interface Props {
    detail?: TorrentDetail | null;
    onClose?: () => void;
    onAction?: (id: number, action: 'pause' | 'resume' | 'recheck' | 'reannounce') => void | Promise<void>;
    onRemove?: (id: number) => void | Promise<void>;
  }

  let {
    detail = null,
    onClose = () => {},
    onAction = () => {},
    onRemove = () => {},
  }: Props = $props();

  let tab = $state<InspectorTab>('general');

  const tabs = $derived<[InspectorTab, string][]>([
    ['general', 'General'],
    ['files', `Files (${detail?.files?.length || 0})`],
    ['peers', `Peers (${detail?.peers?.length || 0})`],
    ['trackers', `Trackers (${detail?.trackers?.length || 0})`],
  ]);

  const heatmapBuckets = $derived.by(() => {
    const pieces = detail?.have_pieces || [];
    if (pieces.length === 0) return [];
    const maxBuckets = 96;
    if (pieces.length <= maxBuckets) {
      return pieces.map((v) => (v ? 1 : 0));
    }
    const out: number[] = [];
    const step = pieces.length / maxBuckets;
    for (let i = 0; i < maxBuckets; i++) {
      const start = Math.floor(i * step);
      const end = Math.max(start + 1, Math.floor((i + 1) * step));
      let sum = 0;
      for (let j = start; j < end && j < pieces.length; j++) {
        sum += pieces[j] ? 1 : 0;
      }
      out.push(sum / (end - start));
    }
    return out;
  });
</script>

{#if detail}
  <section
    class="rounded-[12px] border border-[var(--hairline)] bg-[var(--bg-card)] p-4"
    aria-label="Torrent inspector"
  >
    <div class="flex flex-wrap items-start justify-between gap-3 border-b border-[var(--hairline)] pb-3">
      <div class="min-w-0">
        <h2 class="truncate text-[15px] font-medium text-[var(--text-primary)]">{detail.name}</h2>
        <p class="font-mono-num mt-0.5 text-[12px] text-[var(--text-muted)]">
          {detail.info_hash} · {detail.version} · {detail.piece_count} pieces
        </p>
      </div>
      <div class="flex items-center gap-2">
        {#if detail.state === 'paused'}
          <button
            type="button"
            onclick={() => onAction(detail.id, 'resume')}
            class="inline-flex h-8 items-center gap-1.5 rounded-[8px] border border-[var(--hairline)] bg-[var(--bg-raised)] px-3 text-[13px] font-medium text-[var(--text-primary)] transition-colors hover:border-[var(--hairline-strong)]"
          >
            <Play size={14} strokeWidth={1.5} />
            Resume
          </button>
        {:else}
          <button
            type="button"
            onclick={() => onAction(detail.id, 'pause')}
            class="inline-flex h-8 items-center gap-1.5 rounded-[8px] border border-[var(--hairline)] bg-[var(--bg-raised)] px-3 text-[13px] font-medium text-[var(--text-primary)] transition-colors hover:border-[var(--hairline-strong)]"
          >
            <Pause size={14} strokeWidth={1.5} />
            Pause
          </button>
        {/if}
        <button
          type="button"
          onclick={() => onAction(detail.id, 'recheck')}
          class="inline-flex h-8 items-center gap-1.5 rounded-[8px] border border-[var(--hairline)] bg-[var(--bg-raised)] px-3 text-[13px] text-[var(--text-secondary)] transition-colors hover:text-[var(--text-primary)]"
        >
          <RefreshCw size={14} strokeWidth={1.5} />
          Recheck
        </button>
        <button
          type="button"
          onclick={() => onAction(detail.id, 'reannounce')}
          class="inline-flex h-8 items-center gap-1.5 rounded-[8px] border border-[var(--hairline)] bg-[var(--bg-raised)] px-3 text-[13px] text-[var(--text-secondary)] transition-colors hover:text-[var(--text-primary)]"
        >
          <Radio size={14} strokeWidth={1.5} />
          Announce
        </button>
        <button
          type="button"
          onclick={() => onRemove(detail.id)}
          class="inline-flex h-8 items-center gap-1.5 rounded-[8px] border border-[var(--hairline)] bg-[var(--bg-raised)] px-3 text-[13px] text-[var(--err)] transition-colors hover:border-[var(--err)]/40"
        >
          <Trash2 size={14} strokeWidth={1.5} />
          Remove
        </button>
        <button
          type="button"
          onclick={onClose}
          aria-label="Close inspector"
          class="inline-flex h-8 w-8 items-center justify-center rounded-[8px] text-[var(--text-muted)] transition-colors hover:bg-[var(--bg-raised)] hover:text-[var(--text-primary)]"
        >
          <X size={16} strokeWidth={1.5} />
        </button>
      </div>
    </div>

    {#if heatmapBuckets.length > 0}
      <div class="mt-3">
        <div class="mb-1.5 flex items-center justify-between text-[12px] text-[var(--text-muted)]">
          <span>Piece map</span>
          <span class="font-mono-num">{(detail.progress * 100).toFixed(1)}%</span>
        </div>
        <div
          class="flex h-2.5 w-full overflow-hidden rounded-[4px] border border-[var(--hairline)] bg-[var(--bg-raised)]"
        >
          {#each heatmapBuckets as ratio}
            <div
              class="h-full flex-1"
              style="background-color: var(--accent); opacity: {ratio === 0 ? 0 : 0.25 + ratio * 0.75};"
            ></div>
          {/each}
        </div>
      </div>
    {/if}

    <div class="mt-4 flex items-center gap-2 border-b border-[var(--hairline)] pb-2">
      {#each tabs as [key, label]}
        <button
          type="button"
          onclick={() => (tab = key)}
          class="h-7 rounded-[6px] px-2.5 text-[13px] transition-colors {tab === key
            ? 'bg-[var(--bg-raised)] font-medium text-[var(--text-primary)]'
            : 'text-[var(--text-secondary)] hover:text-[var(--text-primary)]'}"
        >
          {label}
        </button>
      {/each}
    </div>

    <div class="mt-3 max-h-56 overflow-auto">
      {#if tab === 'general'}
        <div class="grid grid-cols-2 gap-3 text-[13px] sm:grid-cols-4">
          <div>
            <div class="text-[12px] text-[var(--text-muted)]">Downloaded</div>
            <div class="font-mono-num mt-0.5 text-[var(--text-primary)]">
              {formatBytes(detail.verified_bytes)} / {formatBytes(detail.wanted_bytes)}
            </div>
          </div>
          <div>
            <div class="text-[12px] text-[var(--text-muted)]">Uploaded</div>
            <div class="font-mono-num mt-0.5 text-[var(--text-primary)]">
              {formatBytes(detail.uploaded_bytes)}
            </div>
          </div>
          <div>
            <div class="text-[12px] text-[var(--text-muted)]">ETA</div>
            <div class="font-mono-num mt-0.5 text-[var(--text-primary)]">
              {formatEta(detail.eta_seconds)}
            </div>
          </div>
          <div>
            <div class="text-[12px] text-[var(--text-muted)]">Save path</div>
            <div class="mt-0.5 truncate text-[var(--text-secondary)]">{detail.save_path}</div>
          </div>
        </div>
      {:else if tab === 'files'}
        <table class="w-full text-left text-[13px]">
          <thead class="text-[12px] text-[var(--text-muted)]">
            <tr>
              <th class="py-1.5 font-normal">Path</th>
              <th class="py-1.5 text-right font-normal">Size</th>
              <th class="py-1.5 text-right font-normal">Done</th>
            </tr>
          </thead>
          <tbody class="divide-y divide-[var(--hairline)]">
            {#each detail.files || [] as f}
              {@const pct = f.length > 0 ? (f.completed_bytes / f.length) * 100 : 100}
              <tr>
                <td class="py-1.5 pr-3 text-[var(--text-primary)]">{f.path}</td>
                <td class="font-mono-num py-1.5 text-right text-[var(--text-secondary)]">
                  {formatBytes(f.length)}
                </td>
                <td class="font-mono-num py-1.5 text-right text-[var(--text-secondary)]">
                  {pct.toFixed(1)}%
                </td>
              </tr>
            {/each}
          </tbody>
        </table>
      {:else if tab === 'peers'}
        <table class="w-full text-left text-[13px]">
          <thead class="text-[12px] text-[var(--text-muted)]">
            <tr>
              <th class="py-1.5 font-normal">Address</th>
              <th class="py-1.5 font-normal">Client</th>
              <th class="py-1.5 text-right font-normal">Down</th>
              <th class="py-1.5 text-right font-normal">Up</th>
              <th class="py-1.5 text-right font-normal">Progress</th>
            </tr>
          </thead>
          <tbody class="divide-y divide-[var(--hairline)]">
            {#each detail.peers || [] as p}
              <tr>
                <td class="font-mono-num py-1.5 text-[var(--text-primary)]">{p.address}</td>
                <td class="py-1.5 text-[var(--text-secondary)]">{p.client || '—'}</td>
                <td class="font-mono-num py-1.5 text-right text-[var(--ok)]">
                  {formatRate(p.download_bps)}
                </td>
                <td class="font-mono-num py-1.5 text-right text-[var(--accent)]">
                  {formatRate(p.upload_bps)}
                </td>
                <td class="font-mono-num py-1.5 text-right text-[var(--text-secondary)]">
                  {(p.progress * 100).toFixed(0)}%
                </td>
              </tr>
            {/each}
          </tbody>
        </table>
      {:else}
        <table class="w-full text-left text-[13px]">
          <thead class="text-[12px] text-[var(--text-muted)]">
            <tr>
              <th class="py-1.5 font-normal">URL</th>
              <th class="py-1.5 font-normal">Status</th>
              <th class="py-1.5 text-right font-normal">Seeds</th>
              <th class="py-1.5 text-right font-normal">Peers</th>
            </tr>
          </thead>
          <tbody class="divide-y divide-[var(--hairline)]">
            {#each detail.trackers || [] as tr}
              <tr>
                <td class="py-1.5 pr-3 text-[var(--text-primary)]">{tr.url}</td>
                <td class="py-1.5 text-[var(--text-secondary)]">{tr.status}</td>
                <td class="font-mono-num py-1.5 text-right text-[var(--text-secondary)]">
                  {tr.seeders}
                </td>
                <td class="font-mono-num py-1.5 text-right text-[var(--text-secondary)]">
                  {tr.leechers}
                </td>
              </tr>
            {/each}
          </tbody>
        </table>
      {/if}
    </div>
  </section>
{/if}
