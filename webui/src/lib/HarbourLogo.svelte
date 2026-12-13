<script lang="ts">
  interface Props {
    size?: number;
    class?: string;
  }

  let { size = 24, class: className = '' }: Props = $props();
</script>

<svg
  xmlns="http://www.w3.org/2000/svg"
  viewBox="0 0 24 24"
  width={size}
  height={size}
  class={className}
  aria-hidden="true"
>
  <polygon points="2,2 7,2 7,6 14,6 14,8 11,11 7,11 7,19 2,19" fill="var(--logo-hull)" />
  <polygon points="22,22 17,22 17,18 10,18 10,16 13,13 17,13 17,5 22,5" fill="var(--logo-channel)" />
</svg>
