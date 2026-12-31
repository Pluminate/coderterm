#pragma once
// Terminal engine, part of CoderTerm: change it only from the CoderTerm repository.
#include <stddef.h>
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif
typedef void (*te_data_cb)(void *user, uint64_t id, const uint8_t *data, size_t len);
typedef void (*te_exit_cb)(void *user, uint64_t id);
uint64_t te_pty_spawn(const char *cwd, uint16_t cols, uint16_t rows, te_data_cb on_data, te_exit_cb on_exit, void *user); // 0 on failure
void te_pty_write(uint64_t id, const uint8_t *data, size_t len);
void te_pty_resize(uint64_t id, uint16_t cols, uint16_t rows);
void te_pty_kill(uint64_t id);
char *te_pty_cwd(uint64_t id); // shell working directory or NULL; free with te_string_free
int te_pty_has_foreground_process(uint64_t id); // 1 if a foreground child process is running
void te_string_free(char *s);
void te_set_shell(const char *path); // overrides the detected shell; set before the first spawn
void te_set_term_program(const char *name); // TERM_PROGRAM for new shells; set before the first spawn
#ifdef __cplusplus
}
#endif
