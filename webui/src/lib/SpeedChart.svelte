<script lang="ts">
  import { formatRate, type SpeedSample } from './api';

  interface Props {
    samples?: SpeedSample[];
  }

  let { samples = [] }: Props = $props();

  const W = 720;
  const H = 176;
  const PAD_L = 8;
  const PAD_R = 8;
  const PAD_T = 12;
  const PAD_B = 20;

  let maxBps = $derived.by(() => {
    let m = 64 * 1024;
    for (const s of samples) {
      if (s.dl > m) m = s.dl;
      if (s.ul > m) m = s.ul;
    }
    return m * 1.15;
  });

  function buildPath(key: keyof SpeedSample): string {
    if (samples.length < 2) return '';
    const innerW = W - PAD_L - PAD_R;
    const innerH = H - PAD_T - PAD_B;
    return samples
      .map((s, idx) => {
        const x = PAD_L + (idx / Math.max(1, samples.length - 1)) * innerW;
        const y = PAD_T + innerH - Math.min(1, s[key] / maxBps) * innerH;
        return `${idx === 0 ? 'M' : 'L'}${x.toFixed(1)},${y.toFixed(1)}`;
      })
      .join(' ');
  }

  let dlPath = $derived(buildPath('dl'));
  let ulPath = $derived(buildPath('ul'));
  let dlArea = $derived(
    dlPath
      ? `${dlPath} L${(W - PAD_R).toFixed(1)},${(H - PAD_B).toFixed(1)} L${PAD_L},${(H - PAD_B).toFixed(1)} Z`
      : ''
  );
</script>

<div
  class="rounded-[12px] border border-[var(--hairline)] bg-[var(--bg-card)] p-4"
>
  <div class="mb-3 flex items-center justify-between gap-4">
    <div class="flex items-center gap-4">
      <span class="text-[13px] font-medium text-[var(--text-primary)]">Throughput</span>
      <div class="flex items-center gap-3 text-[12px] text-[var(--text-secondary)]">
        <span class="flex items-center gap-1.5">
          <span class="inline-block h-2 w-2 rounded-full bg-[var(--ok)]"></span>
          Download
        </span>
        <span class="flex items-center gap-1.5">
          <span class="inline-block h-2 w-2 rounded-full bg-[var(--accent)]"></span>
          Upload
        </span>
      </div>
    </div>
    <span class="font-mono-num text-[12px] text-[var(--text-muted)]">
      Peak {formatRate(maxBps / 1.15)}
    </span>
  </div>

  <svg viewBox="0 0 {W} {H}" class="h-44 w-full overflow-visible" aria-label="Transfer throughput chart">
    {#each [0.25, 0.5, 0.75, 1] as frac}
      {@const y = PAD_T + (H - PAD_T - PAD_B) * (1 - frac)}
      <line
        x1={PAD_L}
        y1={y}
        x2={W - PAD_R}
        y2={y}
        stroke="var(--hairline)"
        stroke-dasharray="3 3"
      />
    {/each}

    {#if dlArea}
      <path d={dlArea} fill="var(--ok)" fill-opacity="0.08" />
    {/if}
    {#if dlPath}
      <path d={dlPath} fill="none" stroke="var(--ok)" stroke-width="1.75" stroke-linejoin="round" />
    {/if}
    {#if ulPath}
      <path d={ulPath} fill="none" stroke="var(--accent)" stroke-width="1.75" stroke-linejoin="round" />
    {/if}

    <text x={PAD_L} y={H - 4} fill="var(--text-muted)" class="font-mono-num text-[10px]">
      -60s
    </text>
    <text
      x={W - PAD_R}
      y={H - 4}
      text-anchor="end"
      fill="var(--text-muted)"
      class="font-mono-num text-[10px]"
    >
      Now
    </text>
  </svg>
</div>
