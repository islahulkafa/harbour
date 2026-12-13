<script lang="ts">
  import { onMount } from 'svelte';
  import HarbourLogo from './lib/HarbourLogo.svelte';
  import {
    Layers,
    ArrowDown,
    ArrowUp,
    PauseCircle,
    CheckCircle2,
    Search,
    Plus,
    Gauge,
    Sun,
    Moon,
    LogOut,
    Play,
    Pause,
  } from 'lucide-svelte';
  import {
    ApiError,
    apiFetch,
    getStoredToken,
    setStoredToken,
    formatBytes,
    formatRate,
    formatEta,
    type AddTorrentPayload,
    type SessionStatus,
    type SpeedSample,
    type TorrentDetail,
    type TorrentsResponse,
    type TorrentSummary,
  } from './lib/api';
  import SpeedChart from './lib/SpeedChart.svelte';
  import InspectorDrawer from './lib/InspectorDrawer.svelte';
  import AddModal from './lib/AddModal.svelte';

  let tokenInput = $state('');
  let authed = $state(Boolean(getStoredToken()));
  let authError = $state('');
  let dark = $state(true);
  let status = $state<SessionStatus | null>(null);
  let torrents = $state<TorrentSummary[]>([]);
  let selectedId = $state<number | null>(null);
  let selectedDetail = $state<TorrentDetail | null>(null);
  let filter = $state('all');
  let search = $state('');
  let addOpen = $state(false);
  let speedSamples = $state<SpeedSample[]>([]);
  let searchEl = $state<HTMLInputElement | null>(null);

  const navItems = [
    { id: 'all', label: 'All transfers', icon: Layers },
    { id: 'downloading', label: 'Downloading', icon: ArrowDown },
    { id: 'seeding', label: 'Seeding', icon: ArrowUp },
    { id: 'paused', label: 'Paused', icon: PauseCircle },
    { id: 'checking', label: 'Checking', icon: CheckCircle2 },
  ];

  let filteredTorrents = $derived.by(() => {
    const q = search.trim().toLowerCase();
    return torrents.filter((t) => {
      if (filter !== 'all' && t.state !== filter) return false;
      if (q && !t.name.toLowerCase().includes(q)) return false;
      return true;
    });
  });

  function toggleTheme(): void {
    dark = !dark;
    document.documentElement.classList.toggle('dark', dark);
  }

  async function refresh(): Promise<void> {
    if (!authed) return;
    try {
      const [st, list] = await Promise.all([
        apiFetch<SessionStatus>('/api/v1/status'),
        apiFetch<TorrentsResponse>('/api/v1/torrents'),
      ]);
      status = st;
      torrents = list.torrents || [];
      speedSamples = [
        ...speedSamples.slice(-59),
        { dl: st.total_download_bps || 0, ul: st.total_upload_bps || 0 },
      ];
      if (selectedId != null) {
        selectedDetail = await apiFetch<TorrentDetail>(`/api/v1/torrents/${selectedId}`).catch(
          () => null
        );
        if (!selectedDetail) selectedId = null;
      }
    } catch (err) {
      if (err instanceof ApiError && err.status === 401) {
        authed = false;
        setStoredToken('');
        authError = 'Session expired or invalid token';
      }
    }
  }

  async function signIn(e: SubmitEvent): Promise<void> {
    e.preventDefault();
    authError = '';
    setStoredToken(tokenInput.trim());
    authed = true;
    await refresh();
  }

  function signOut(): void {
    setStoredToken('');
    authed = false;
    status = null;
    torrents = [];
    selectedId = null;
    selectedDetail = null;
  }

  async function selectTorrent(id: number): Promise<void> {
    selectedId = id;
    selectedDetail = await apiFetch<TorrentDetail>(`/api/v1/torrents/${id}`).catch(() => null);
  }

  async function torrentAction(
    id: number,
    action: 'pause' | 'resume' | 'recheck' | 'reannounce'
  ): Promise<void> {
    await apiFetch(`/api/v1/torrents/${id}/${action}`, { method: 'POST', body: '{}' });
    await refresh();
  }

  async function removeTorrent(id: number): Promise<void> {
    await apiFetch(`/api/v1/torrents/${id}?delete_files=false`, { method: 'DELETE' });
    if (selectedId === id) {
      selectedId = null;
      selectedDetail = null;
    }
    await refresh();
  }

  async function toggleAltSpeed(): Promise<void> {
    if (!status) return;
    await apiFetch('/api/v1/limits', {
      method: 'POST',
      body: JSON.stringify({ alt_speed_enabled: !status.alt_speed_active }),
    });
    await refresh();
  }

  async function addTorrent(payload: AddTorrentPayload): Promise<void> {
    await apiFetch('/api/v1/torrents', { method: 'POST', body: JSON.stringify(payload) });
    await refresh();
  }

  function handleKeydown(e: KeyboardEvent): void {
    if (!authed || addOpen) return;
    const tag = (e.target as HTMLElement | null)?.tagName;
    if (tag === 'INPUT' || tag === 'TEXTAREA') return;
    if (e.key === '/') {
      e.preventDefault();
      searchEl?.focus();
    } else if (e.key === 'a' || e.key === 'A') {
      e.preventDefault();
      addOpen = true;
    }
  }

  onMount(() => {
    refresh();
    const timer = setInterval(refresh, 1500);
    return () => clearInterval(timer);
  });
</script>

<svelte:window onkeydown={handleKeydown} />

{#if !authed}
  <main class="flex min-h-screen items-center justify-center p-6">
    <div
      class="w-full max-w-sm rounded-[14px] border border-[var(--hairline-strong)] bg-[var(--bg-card)] p-6"
    >
      <div class="mb-5 flex items-center gap-3">
        <HarbourLogo size={24} class="h-6 w-6 shrink-0" />
        <span class="text-[17px] font-semibold tracking-tight text-[var(--text-primary)]">
          Harbour
        </span>
      </div>
      <h1 class="text-[15px] font-medium text-[var(--text-primary)]">Connect to daemon</h1>
      <p class="mt-1 text-[13px] text-[var(--text-secondary)]">
        Enter the API token from Settings or the CLI daemon output.
      </p>

      <form onsubmit={signIn} class="mt-4 space-y-3">
        <input
          type="password"
          bind:value={tokenInput}
          placeholder="API token"
          class="font-mono-num h-9 w-full rounded-[8px] border border-[var(--hairline)] bg-[var(--bg-raised)] px-3 text-[13px] text-[var(--text-primary)] placeholder:text-[var(--text-muted)] focus:border-[var(--accent)] focus:outline-none"
        />
        {#if authError}
          <p class="text-[12px] text-[var(--err)]">{authError}</p>
        {/if}
        <button
          type="submit"
          class="h-9 w-full rounded-[8px] bg-[var(--accent)] text-[13px] font-medium text-[var(--accent-contrast)]"
        >
          Sign in
        </button>
      </form>
    </div>
  </main>
{:else}
  <div class="flex min-h-screen bg-[var(--bg-canvas)] text-[var(--text-primary)]">
    <aside
      class="hidden w-[240px] shrink-0 flex-col border-r border-[var(--hairline)] bg-[var(--bg-sidebar)] p-4 md:flex"
    >
      <div class="mb-6 flex items-center gap-2.5 px-2">
        <HarbourLogo size={20} class="h-5 w-5 shrink-0" />
        <span class="text-[16px] font-semibold text-[var(--text-primary)]">Harbour</span>
      </div>

      <div class="mb-2 px-2 text-[12px] text-[var(--text-muted)]">Transfers</div>
      <nav class="space-y-1">
        {#each navItems as item}
          {@const Icon = item.icon}
          {@const count =
            item.id === 'all'
              ? torrents.length
              : torrents.filter((t) => t.state === item.id).length}
          <button
            type="button"
            onclick={() => (filter = item.id)}
            class="flex h-8 w-full items-center justify-between rounded-[8px] px-2 text-[13px] transition-colors {filter ===
            item.id
              ? 'bg-[var(--bg-raised)] font-medium text-[var(--text-primary)]'
              : 'text-[var(--text-secondary)] hover:bg-[var(--bg-raised)]/60 hover:text-[var(--text-primary)]'}"
          >
            <span class="flex items-center gap-2.5">
              <Icon size={16} strokeWidth={1.5} class="text-[var(--text-muted)]" />
              <span>{item.label}</span>
            </span>
            <span class="font-mono-num text-[12px] text-[var(--text-muted)]">{count}</span>
          </button>
        {/each}
      </nav>

      <div class="mt-auto border-t border-[var(--hairline)] pt-4 text-[12px] text-[var(--text-muted)]">
        <div class="flex items-center justify-between py-1">
          <span>Listen port</span>
          <span class="font-mono-num text-[var(--text-secondary)]">
            {status?.listen_port ?? '—'}
          </span>
        </div>
        <div class="flex items-center justify-between py-1">
          <span>DHT nodes</span>
          <span class="font-mono-num text-[var(--text-secondary)]">{status?.dht_nodes ?? 0}</span>
        </div>
      </div>
    </aside>

    <div class="flex min-w-0 flex-1 flex-col">
      <header
        class="flex h-14 items-center justify-between gap-3 border-b border-[var(--hairline)] px-6"
      >
        <div class="relative w-full max-w-sm">
          <Search
            size={15}
            strokeWidth={1.5}
            class="pointer-events-none absolute top-1/2 left-3 -translate-y-1/2 text-[var(--text-muted)]"
          />
          <input
            bind:this={searchEl}
            type="text"
            bind:value={search}
            placeholder="Filter torrents"
            class="h-9 w-full rounded-[8px] border border-[var(--hairline)] bg-[var(--bg-raised)] pr-9 pl-9 text-[13px] text-[var(--text-primary)] placeholder:text-[var(--text-muted)] focus:border-[var(--accent)] focus:outline-none"
          />
          <kbd
            class="font-mono-num pointer-events-none absolute top-1/2 right-2.5 -translate-y-1/2 rounded-[4px] border border-[var(--hairline)] px-1.5 py-0.5 text-[11px] text-[var(--text-muted)]"
          >
            /
          </kbd>
        </div>

        <div class="flex items-center gap-2">
          <button
            type="button"
            onclick={() => (addOpen = true)}
            class="inline-flex h-9 shrink-0 items-center gap-2 whitespace-nowrap rounded-[8px] bg-[var(--accent)] px-3.5 text-[13px] font-medium text-[var(--accent-contrast)]"
          >
            <Plus size={16} strokeWidth={1.5} />
            <span>Add</span>
            <kbd class="font-mono-num rounded-[4px] bg-black/20 px-1.5 py-0.5 text-[11px]">A</kbd>
          </button>

          <button
            type="button"
            onclick={toggleAltSpeed}
            title="Toggle alternative speed limits"
            class="inline-flex h-9 shrink-0 items-center gap-1.5 whitespace-nowrap rounded-[8px] border px-3 text-[13px] transition-colors {status?.alt_speed_active
              ? 'border-[var(--accent)] bg-[var(--accent)]/15 text-[var(--text-primary)]'
              : 'border-[var(--hairline)] bg-[var(--bg-raised)] text-[var(--text-secondary)] hover:text-[var(--text-primary)]'}"
          >
            <Gauge size={16} strokeWidth={1.5} />
            <span class="hidden sm:inline">Alt speed</span>
          </button>

          <button
            type="button"
            onclick={toggleTheme}
            aria-label="Toggle theme"
            class="inline-flex h-9 w-9 items-center justify-center rounded-[8px] border border-[var(--hairline)] bg-[var(--bg-raised)] text-[var(--text-secondary)] hover:text-[var(--text-primary)]"
          >
            {#if dark}
              <Sun size={16} strokeWidth={1.5} />
            {:else}
              <Moon size={16} strokeWidth={1.5} />
            {/if}
          </button>

          <button
            type="button"
            onclick={signOut}
            aria-label="Sign out"
            class="inline-flex h-9 w-9 items-center justify-center rounded-[8px] border border-[var(--hairline)] bg-[var(--bg-raised)] text-[var(--text-secondary)] hover:text-[var(--text-primary)]"
          >
            <LogOut size={16} strokeWidth={1.5} />
          </button>
        </div>
      </header>

      <main class="mx-auto w-full max-w-[1440px] space-y-5 p-6">
        <div class="grid grid-cols-2 gap-4 lg:grid-cols-4">
          <div class="rounded-[12px] border border-[var(--hairline)] bg-[var(--bg-card)] p-4">
            <div class="text-[12px] text-[var(--text-muted)]">Download</div>
            <div class="font-mono-num mt-1 text-[22px] font-medium text-[var(--ok)]">
              {formatRate(status?.total_download_bps)}
            </div>
          </div>
          <div class="rounded-[12px] border border-[var(--hairline)] bg-[var(--bg-card)] p-4">
            <div class="text-[12px] text-[var(--text-muted)]">Upload</div>
            <div class="font-mono-num mt-1 text-[22px] font-medium text-[var(--seed)]">
              {formatRate(status?.total_upload_bps)}
            </div>
          </div>
          <div class="rounded-[12px] border border-[var(--hairline)] bg-[var(--bg-card)] p-4">
            <div class="text-[12px] text-[var(--text-muted)]">Session transferred</div>
            <div class="font-mono-num mt-1 text-[22px] font-medium text-[var(--text-primary)]">
              {formatBytes(
                (status?.global_stats?.session_downloaded_bytes || 0) +
                  (status?.global_stats?.session_uploaded_bytes || 0)
              )}
            </div>
          </div>
          <div class="rounded-[12px] border border-[var(--hairline)] bg-[var(--bg-card)] p-4">
            <div class="text-[12px] text-[var(--text-muted)]">Active transfers</div>
            <div class="font-mono-num mt-1 text-[22px] font-medium text-[var(--text-primary)]">
              {torrents.filter((t) => t.state === 'downloading' || t.state === 'seeding').length}
            </div>
          </div>
        </div>

        <SpeedChart samples={speedSamples} />

        <div class="overflow-hidden rounded-[12px] border border-[var(--hairline)] bg-[var(--bg-card)]">
          <table class="w-full text-left text-[13px]">
            <thead class="border-b border-[var(--hairline)] text-[12px] text-[var(--text-muted)]">
              <tr>
                <th class="px-4 py-2.5 font-normal">Name</th>
                <th class="px-3 py-2.5 text-right font-normal">Size</th>
                <th class="px-3 py-2.5 text-right font-normal">Progress</th>
                <th class="px-3 py-2.5 font-normal">Status</th>
                <th class="px-3 py-2.5 text-right font-normal">Down</th>
                <th class="px-3 py-2.5 text-right font-normal">Up</th>
                <th class="px-3 py-2.5 text-right font-normal">ETA</th>
                <th class="px-4 py-2.5 text-right font-normal">Action</th>
              </tr>
            </thead>
            <tbody class="divide-y divide-[var(--hairline)]">
              {#if filteredTorrents.length === 0}
                <tr>
                  <td colspan="8" class="px-4 py-8 text-center text-[var(--text-muted)]">
                    No torrents match the current filter
                  </td>
                </tr>
              {:else}
                {#each filteredTorrents as t (t.id)}
                  <tr
                    onclick={() => selectTorrent(t.id)}
                    class="cursor-pointer transition-colors {selectedId === t.id
                      ? 'bg-[var(--bg-raised)]'
                      : 'hover:bg-[var(--bg-raised)]/50'}"
                  >
                    <td class="max-w-[320px] truncate px-4 py-2.5 font-medium text-[var(--text-primary)]">
                      {t.name || t.info_hash}
                    </td>
                    <td class="font-mono-num px-3 py-2.5 text-right text-[var(--text-secondary)]">
                      {formatBytes(t.wanted_bytes || t.total_bytes)}
                    </td>
                    <td class="font-mono-num px-3 py-2.5 text-right text-[var(--text-primary)]">
                      {(t.progress * 100).toFixed(1)}%
                    </td>
                    <td class="px-3 py-2.5 capitalize text-[var(--text-secondary)]">
                      {t.state.replace('_', ' ')}
                    </td>
                    <td class="font-mono-num px-3 py-2.5 text-right text-[var(--ok)]">
                      {formatRate(t.download_bps)}
                    </td>
                    <td class="font-mono-num px-3 py-2.5 text-right text-[var(--seed)]">
                      {formatRate(t.upload_bps)}
                    </td>
                    <td class="font-mono-num px-3 py-2.5 text-right text-[var(--text-secondary)]">
                      {formatEta(t.eta_seconds)}
                    </td>
                    <td
                      class="px-4 py-2.5 text-right"
                      onclick={(e) => e.stopPropagation()}
                    >
                      {#if t.state === 'paused'}
                        <button
                          type="button"
                          onclick={() => torrentAction(t.id, 'resume')}
                          aria-label="Resume"
                          class="inline-flex h-7 w-7 items-center justify-center rounded-[6px] text-[var(--text-secondary)] hover:bg-[var(--bg-raised)] hover:text-[var(--text-primary)]"
                        >
                          <Play size={14} strokeWidth={1.5} />
                        </button>
                      {:else}
                        <button
                          type="button"
                          onclick={() => torrentAction(t.id, 'pause')}
                          aria-label="Pause"
                          class="inline-flex h-7 w-7 items-center justify-center rounded-[6px] text-[var(--text-secondary)] hover:bg-[var(--bg-raised)] hover:text-[var(--text-primary)]"
                        >
                          <Pause size={14} strokeWidth={1.5} />
                        </button>
                      {/if}
                    </td>
                  </tr>
                {/each}
              {/if}
            </tbody>
          </table>
        </div>

        <InspectorDrawer
          detail={selectedDetail}
          onClose={() => {
            selectedId = null;
            selectedDetail = null;
          }}
          onAction={torrentAction}
          onRemove={removeTorrent}
        />
      </main>
    </div>
  </div>

  <AddModal open={addOpen} onClose={() => (addOpen = false)} onSubmit={addTorrent} />
{/if}
