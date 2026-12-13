<script lang="ts">
  import { X, Upload } from 'lucide-svelte';
  import type { AddTorrentPayload } from './api';

  interface Props {
    open?: boolean;
    onClose?: () => void;
    onSubmit?: (payload: AddTorrentPayload) => Promise<void>;
  }

  let { open = false, onClose = () => {}, onSubmit = async () => {} }: Props = $props();

  let magnet = $state('');
  let savePath = $state('');
  let category = $state('');
  let paused = $state(false);
  let torrentBase64 = $state('');
  let fileName = $state('');
  let errMsg = $state('');
  let busy = $state(false);

  async function handleFile(file: File | undefined): Promise<void> {
    if (!file) return;
    fileName = file.name;
    const buf = await file.arrayBuffer();
    const bytes = new Uint8Array(buf);
    let bin = '';
    for (let i = 0; i < bytes.length; i++) {
      bin += String.fromCharCode(bytes[i]);
    }
    torrentBase64 = btoa(bin);
  }

  async function submit(e: SubmitEvent): Promise<void> {
    e.preventDefault();
    errMsg = '';
    if (!magnet.trim() && !torrentBase64) {
      errMsg = 'Enter a magnet URI or select a .torrent file';
      return;
    }
    busy = true;
    try {
      await onSubmit({
        magnet: magnet.trim() || undefined,
        torrent_base64: torrentBase64 || undefined,
        save_path: savePath.trim() || undefined,
        category: category.trim() || undefined,
        paused,
      });
      magnet = '';
      torrentBase64 = '';
      fileName = '';
      onClose();
    } catch (err) {
      errMsg = err instanceof Error ? err.message : 'Failed to add torrent';
    } finally {
      busy = false;
    }
  }
</script>

{#if open}
  <div
    class="fixed inset-0 z-50 flex items-center justify-center bg-black/50 p-4"
    role="dialog"
    aria-modal="true"
    aria-label="Add torrent"
  >
    <div
      class="w-full max-w-lg rounded-[14px] border border-[var(--hairline-strong)] bg-[var(--bg-card)] p-5"
    >
      <div class="mb-4 flex items-center justify-between">
        <h2 class="text-[16px] font-medium text-[var(--text-primary)]">Add torrent</h2>
        <button
          type="button"
          onclick={onClose}
          class="inline-flex h-8 w-8 items-center justify-center rounded-[8px] text-[var(--text-muted)] hover:bg-[var(--bg-raised)] hover:text-[var(--text-primary)]"
        >
          <X size={16} strokeWidth={1.5} />
        </button>
      </div>

      <form onsubmit={submit} class="space-y-4">
        <div>
          <label class="mb-1.5 block text-[12px] text-[var(--text-secondary)]" for="magnet-input">
            Magnet link
          </label>
          <textarea
            id="magnet-input"
            rows="3"
            bind:value={magnet}
            placeholder="magnet:?xt=urn:btih:..."
            class="w-full rounded-[8px] border border-[var(--hairline)] bg-[var(--bg-raised)] px-3 py-2 text-[13px] text-[var(--text-primary)] placeholder:text-[var(--text-muted)] focus:border-[var(--accent)] focus:outline-none"
          ></textarea>
        </div>

        <div>
          <label
            class="flex cursor-pointer items-center justify-center gap-2 rounded-[8px] border border-dashed border-[var(--hairline-strong)] bg-[var(--bg-raised)] px-3 py-3 text-[13px] text-[var(--text-secondary)] hover:border-[var(--accent)]"
          >
            <Upload size={16} strokeWidth={1.5} />
            <span>{fileName || 'Choose .torrent file'}</span>
            <input
              type="file"
              accept=".torrent"
              class="hidden"
              onchange={(e) => handleFile(e.currentTarget.files?.[0])}
            />
          </label>
        </div>

        <div class="grid grid-cols-1 gap-3 sm:grid-cols-2">
          <div>
            <label class="mb-1.5 block text-[12px] text-[var(--text-secondary)]" for="save-path">
              Save folder (optional)
            </label>
            <input
              id="save-path"
              type="text"
              bind:value={savePath}
              placeholder="Default download folder"
              class="h-9 w-full rounded-[8px] border border-[var(--hairline)] bg-[var(--bg-raised)] px-3 text-[13px] text-[var(--text-primary)] placeholder:text-[var(--text-muted)] focus:border-[var(--accent)] focus:outline-none"
            />
          </div>
          <div>
            <label class="mb-1.5 block text-[12px] text-[var(--text-secondary)]" for="category">
              Category (optional)
            </label>
            <input
              id="category"
              type="text"
              bind:value={category}
              placeholder="e.g. Linux"
              class="h-9 w-full rounded-[8px] border border-[var(--hairline)] bg-[var(--bg-raised)] px-3 text-[13px] text-[var(--text-primary)] placeholder:text-[var(--text-muted)] focus:border-[var(--accent)] focus:outline-none"
            />
          </div>
        </div>

        <label class="flex items-center gap-2 text-[13px] text-[var(--text-secondary)]">
          <input type="checkbox" bind:checked={paused} class="h-4 w-4 accent-[var(--accent)]" />
          Start paused
        </label>

        {#if errMsg}
          <p class="text-[13px] text-[var(--err)]">{errMsg}</p>
        {/if}

        <div class="flex justify-end gap-2 pt-2">
          <button
            type="button"
            onclick={onClose}
            class="h-9 rounded-[8px] border border-[var(--hairline)] bg-[var(--bg-raised)] px-4 text-[13px] text-[var(--text-secondary)] hover:text-[var(--text-primary)]"
          >
            Cancel
          </button>
          <button
            type="submit"
            disabled={busy}
            class="h-9 rounded-[8px] bg-[var(--accent)] px-4 text-[13px] font-medium text-[var(--accent-contrast)] transition-opacity disabled:opacity-60"
          >
            {busy ? 'Adding…' : 'Add torrent'}
          </button>
        </div>
      </form>
    </div>
  </div>
{/if}
