#include "cr_auto_heal.h"

#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "cr_game_monitor.h"
#include "cr_log.h"
#include "cr_memory.h"
#include "cr_paths.h"
#include "third_party/cJSON.h"

#define CR_LEARNED_MAX 256
#define CR_AOB_CHUNK_BYTES (64 * 1024)
#define CR_AOB_MAX_SCAN_BYTES (64ULL * 1024ULL * 1024ULL)

typedef struct {
  char title_id[16];
  char app_version[32];
  uint64_t orig_off;
  uint64_t new_off;
  char off_hex[128];
} cr_learned_entry_t;

static pthread_mutex_t g_learned_lock = PTHREAD_MUTEX_INITIALIZER;
static cr_learned_entry_t g_learned[CR_LEARNED_MAX];
static int g_learned_n = 0;

static void format_sig_hex(const uint8_t *bytes, size_t len, char *out, size_t cap) {
  size_t use = len > 48 ? 48 : len;
  bytes_to_hex(bytes, use, out, cap);
}

void cr_learned_load(void) {
  char *text = NULL;
  if (read_file_text(CHEATRUNNER_LEARNED_OFFSETS_PATH, &text) != 0 || !text) {
    return;
  }
  cJSON *root = cJSON_Parse(text);
  free(text);
  if (!cJSON_IsArray(root)) {
    cJSON_Delete(root);
    return;
  }

  pthread_mutex_lock(&g_learned_lock);
  g_learned_n = 0;
  cJSON *item = NULL;
  cJSON_ArrayForEach(item, root) {
    if (g_learned_n >= CR_LEARNED_MAX) break;
    cJSON *tid_j = cJSON_GetObjectItemCaseSensitive(item, "title_id");
    cJSON *ver_j = cJSON_GetObjectItemCaseSensitive(item, "app_version");
    cJSON *orig_j = cJSON_GetObjectItemCaseSensitive(item, "orig_off");
    cJSON *new_j = cJSON_GetObjectItemCaseSensitive(item, "new_off");
    cJSON *hex_j = cJSON_GetObjectItemCaseSensitive(item, "off_hex");
    if (!cJSON_IsString(tid_j) || !cJSON_IsString(orig_j) ||
        !cJSON_IsString(new_j) || !cJSON_IsString(hex_j)) {
      continue;
    }
    uint64_t orig_off = 0, new_off = 0;
    if (parse_offset_hex_checked(orig_j->valuestring, &orig_off) != 0 ||
        parse_offset_hex_checked(new_j->valuestring, &new_off) != 0) {
      continue;
    }
    cr_learned_entry_t *e = &g_learned[g_learned_n++];
    memset(e, 0, sizeof(*e));
    snprintf(e->title_id, sizeof(e->title_id), "%s", tid_j->valuestring);
    snprintf(e->app_version, sizeof(e->app_version), "%s",
             cJSON_IsString(ver_j) && ver_j->valuestring ? ver_j->valuestring : "");
    e->orig_off = orig_off;
    e->new_off = new_off;
    snprintf(e->off_hex, sizeof(e->off_hex), "%s", hex_j->valuestring);
  }
  pthread_mutex_unlock(&g_learned_lock);
  cJSON_Delete(root);
}

void cr_learned_save(void) {
  cJSON *root = cJSON_CreateArray();
  if (!root) return;

  pthread_mutex_lock(&g_learned_lock);
  for (int i = 0; i < g_learned_n; i++) {
    const cr_learned_entry_t *e = &g_learned[i];
    cJSON *obj = cJSON_CreateObject();
    if (!obj) continue;
    char orig_s[32], new_s[32];
    snprintf(orig_s, sizeof(orig_s), "0x%llx", (unsigned long long)e->orig_off);
    snprintf(new_s, sizeof(new_s), "0x%llx", (unsigned long long)e->new_off);
    cJSON_AddStringToObject(obj, "title_id", e->title_id);
    cJSON_AddStringToObject(obj, "app_version", e->app_version);
    cJSON_AddStringToObject(obj, "orig_off", orig_s);
    cJSON_AddStringToObject(obj, "new_off", new_s);
    cJSON_AddStringToObject(obj, "off_hex", e->off_hex);
    cJSON_AddItemToArray(root, obj);
  }
  pthread_mutex_unlock(&g_learned_lock);

  char *json = cJSON_PrintUnformatted(root);
  cJSON_Delete(root);
  if (json) {
    (void)write_file_atomic(CHEATRUNNER_LEARNED_OFFSETS_PATH,
                            (const uint8_t *)json, strlen(json));
    free(json);
  }
}

int cr_learned_lookup(const char *title_id, const char *app_version,
                      uint64_t orig_off, const uint8_t *off_bytes, size_t off_len,
                      uint64_t *out_new_off) {
  if (!title_id || !off_bytes || off_len == 0 || !out_new_off) return 0;
  char sig[128];
  format_sig_hex(off_bytes, off_len, sig, sizeof(sig));
  const char *ver = app_version ? app_version : "";

  int found = 0;
  pthread_mutex_lock(&g_learned_lock);
  for (int i = 0; i < g_learned_n; i++) {
    const cr_learned_entry_t *e = &g_learned[i];
    if (strcmp(e->title_id, title_id) == 0 &&
        strcmp(e->app_version, ver) == 0 &&
        e->orig_off == orig_off &&
        strcmp(e->off_hex, sig) == 0) {
      *out_new_off = e->new_off;
      found = 1;
      break;
    }
  }
  pthread_mutex_unlock(&g_learned_lock);
  return found;
}

void cr_learned_record(const char *title_id, const char *app_version,
                       uint64_t orig_off, const uint8_t *off_bytes, size_t off_len,
                       uint64_t new_off) {
  if (!title_id || !off_bytes || off_len == 0) return;
  char sig[128];
  format_sig_hex(off_bytes, off_len, sig, sizeof(sig));
  const char *ver = app_version ? app_version : "";

  pthread_mutex_lock(&g_learned_lock);
  int idx = -1;
  for (int i = 0; i < g_learned_n; i++) {
    if (strcmp(g_learned[i].title_id, title_id) == 0 &&
        strcmp(g_learned[i].app_version, ver) == 0 &&
        g_learned[i].orig_off == orig_off &&
        strcmp(g_learned[i].off_hex, sig) == 0) {
      idx = i;
      break;
    }
  }
  if (idx < 0) {
    if (g_learned_n < CR_LEARNED_MAX) {
      idx = g_learned_n++;
    } else {
      memmove(&g_learned[0], &g_learned[1],
              (CR_LEARNED_MAX - 1) * sizeof(g_learned[0]));
      idx = CR_LEARNED_MAX - 1;
    }
  }
  cr_learned_entry_t *e = &g_learned[idx];
  memset(e, 0, sizeof(*e));
  snprintf(e->title_id, sizeof(e->title_id), "%s", title_id);
  snprintf(e->app_version, sizeof(e->app_version), "%s", ver);
  e->orig_off = orig_off;
  e->new_off = new_off;
  snprintf(e->off_hex, sizeof(e->off_hex), "%s", sig);
  pthread_mutex_unlock(&g_learned_lock);

  cr_learned_save();
}

static void scan_region_for_aob(pid_t pid, uint64_t start, uint64_t end,
                                const uint8_t *needle, size_t nlen,
                                uint8_t *buf, intptr_t *match_addr,
                                int *match_count, uint64_t *scanned_total) {
  if (end <= start || nlen == 0 || *match_count > 1) return;
  uint64_t cursor = start;
  while (cursor < end && *scanned_total < CR_AOB_MAX_SCAN_BYTES && *match_count <= 1) {
    uint64_t rem = end - cursor;
    size_t chunk = rem > CR_AOB_CHUNK_BYTES ? CR_AOB_CHUNK_BYTES : (size_t)rem;
    if (chunk < nlen) break;
    if (read_process_memory(pid, (intptr_t)cursor, buf, chunk) == 0) {
      for (size_t i = 0; i + nlen <= chunk; i++) {
        if (buf[i] == needle[0] && memcmp(buf + i, needle, nlen) == 0) {
          *match_addr = (intptr_t)(cursor + i);
          (*match_count)++;
          if (*match_count > 1) return;
        }
      }
    }
    *scanned_total += chunk;
    if (chunk <= nlen - 1) break;
    cursor += chunk - (nlen - 1);
  }
}

int cr_aob_relocate(pid_t pid, intptr_t prefer_base,
                    const uint8_t *off_bytes, size_t off_len,
                    intptr_t *out_addr, int *out_match_count) {
  if (out_addr) *out_addr = 0;
  if (out_match_count) *out_match_count = 0;
  if (pid <= 0 || !off_bytes || off_len < CR_AOB_MIN_LEN || off_len > 256 || !out_addr) {
    return -1;
  }

  vm_region_t *regions = malloc(VMMAP_MAX * sizeof(*regions));
  uint8_t *buf = malloc(CR_AOB_CHUNK_BYTES);
  if (!regions || !buf) {
    free(regions);
    free(buf);
    return -1;
  }

  int count = vmmap_read(pid, regions, VMMAP_MAX);
  intptr_t match_addr = 0;
  int match_count = 0;
  uint64_t scanned_total = 0;

  /* Pass 1: executable region containing prefer_base (most likely eboot .text). */
  for (int i = 0; i < count && match_count <= 1; i++) {
    if ((regions[i].prot & VME_PROT_EXEC) == 0) continue;
    if (prefer_base > 0 &&
        (uint64_t)prefer_base >= regions[i].start &&
        (uint64_t)prefer_base < regions[i].end) {
      scan_region_for_aob(pid, regions[i].start, regions[i].end, off_bytes,
                          off_len, buf, &match_addr, &match_count, &scanned_total);
    }
  }

  /* Pass 2: remaining executable regions if still 0 matches. */
  if (match_count == 0) {
    for (int i = 0; i < count && match_count <= 1; i++) {
      if ((regions[i].prot & VME_PROT_EXEC) == 0) continue;
      if (prefer_base > 0 &&
          (uint64_t)prefer_base >= regions[i].start &&
          (uint64_t)prefer_base < regions[i].end) {
        continue;
      }
      scan_region_for_aob(pid, regions[i].start, regions[i].end, off_bytes,
                          off_len, buf, &match_addr, &match_count, &scanned_total);
    }
  }

  free(regions);
  free(buf);
  if (out_match_count) *out_match_count = match_count;
  if (match_count == 1) {
    *out_addr = match_addr;
    return 0;
  }
  return -1;
}
