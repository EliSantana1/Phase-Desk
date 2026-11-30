<script setup lang="ts">
// Phase Desk Host updates itself: a newer release, offered on the Overview page (and in the
// tray, and on this computer's card in Phase Desk). The host downloads it, checks it and installs it.
import { computed, onBeforeUnmount, onMounted, ref } from 'vue';
import { useI18n } from 'vue-i18n';

import { ApiError, apiGet, apiPost } from '@/api/client';
import { AppButton, InlineAlert } from '@/components/ui';

interface HostUpdate {
  version: string;
  available: string;
  state: string;
}

const { t } = useI18n();
const info = ref<HostUpdate | null>(null);
const busy = ref(false);
const error = ref('');
let timer: number | undefined;

const working = computed(() => info.value?.state === 'downloading' || info.value?.state === 'installing');
const failure = computed(() =>
  error.value || (info.value?.state.startsWith('failed') ? info.value.state.replace(/^failed:\s*/, '') : ''),
);

async function load(): Promise<void> {
  try {
    info.value = await apiGet<HostUpdate>('/api/host-update');
  } catch {
    // While the host restarts after an update the page can't reach it; the next try will.
  }
}

async function install(): Promise<void> {
  if (!info.value?.available) return;
  busy.value = true;
  error.value = '';
  try {
    await apiPost('/api/host-update', { version: info.value.available });
    await load();
  } catch (e) {
    error.value = e instanceof ApiError ? e.message : String(e);
  } finally {
    busy.value = false;
  }
}

onMounted(() => {
  void load();
  timer = window.setInterval(() => void load(), 10000);
});
onBeforeUnmount(() => window.clearInterval(timer));
</script>

<template>
  <InlineAlert
    v-if="info && info.available"
    :tone="failure ? 'warning' : 'info'"
    :title="t('ui.overview.hostUpdate.title', { version: info.available })"
  >
    <template v-if="info.state === 'downloading'">{{ t('ui.overview.hostUpdate.downloading') }}</template>
    <template v-else-if="info.state === 'installing'">{{ t('ui.overview.hostUpdate.installing') }}</template>
    <template v-else-if="failure">{{ failure }}</template>
    <template v-else>{{ t('ui.overview.hostUpdate.body', { version: info.version }) }}</template>
    <template v-if="!working" #actions>
      <AppButton
        icon="download"
        :label="t('ui.overview.hostUpdate.updateNow')"
        variant="primary"
        :busy="busy"
        @click="install"
      />
    </template>
  </InlineAlert>
</template>
