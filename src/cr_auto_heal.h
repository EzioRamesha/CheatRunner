#ifndef CR_AUTO_HEAL_H
#define CR_AUTO_HEAL_H

#include <stddef.h>
#include <stdint.h>
#include <sys/types.h>

#define CR_AOB_MIN_LEN 8

void cr_learned_load(void);
void cr_learned_save(void);

/* Look up a previously learned relocated offset for (title_id, app_version, orig_off, off_bytes).
 * Returns 1 if found and writes *out_new_off, 0 otherwise. */
int cr_learned_lookup(const char *title_id, const char *app_version,
                      uint64_t orig_off, const uint8_t *off_bytes, size_t off_len,
                      uint64_t *out_new_off);

/* Record a newly learned relocated offset and persist to CHEATRUNNER_LEARNED_OFFSETS_PATH. */
void cr_learned_record(const char *title_id, const char *app_version,
                       uint64_t orig_off, const uint8_t *off_bytes, size_t off_len,
                       uint64_t new_off);

/* Scan executable VM regions of pid for a unique match of off_bytes (off_len >= CR_AOB_MIN_LEN).
 * Returns 0 and sets *out_addr when exactly 1 match is found; returns -1 otherwise and sets
 * *out_match_count (0 = not found, >1 = ambiguous). */
int cr_aob_relocate(pid_t pid, intptr_t prefer_base,
                    const uint8_t *off_bytes, size_t off_len,
                    intptr_t *out_addr, int *out_match_count);

#endif /* CR_AUTO_HEAL_H */
