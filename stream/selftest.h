#ifndef STREAM_SELFTEST_H
#define STREAM_SELFTEST_H

#include <stddef.h>
#include <stdint.h>

/* Run the acceptance test on the console itself: wait for voice/game, start
 * Go Live, capture two IDRs + audio levels, stop, and write everything under
 * /data/discord-ng/selftest/<timestamp>/. Returns 0 if the run was started,
 * -1 if one is already running. */
int stream_selftest_start(uint32_t width, uint32_t height, uint32_t fps, uint32_t bps);

/* JSON for the web UI: {"running":..,"phase":"..","dir":"..","report":{..}|null} */
int stream_selftest_status_json(char *out, size_t cap);

/* Resolve a file inside the latest run directory. Only plain file names are
 * accepted (no slashes or ".."). Returns 0 on success. */
int stream_selftest_file_path(const char *name, char *out, size_t cap);

#endif
